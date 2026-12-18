#include "stdafx.h"
#include "../../xrEngine/shader_bus.h"
#include "upscaler.h"
#include "r4.h"
#include "../xrRender/fbasicvisual.h"
#include "../../xrEngine/xr_object.h"
#include "../../xrEngine/CustomHUD.h"
#include "../../xrEngine/igame_persistent.h"
#include "../../xrEngine/environment.h"
#include "../xrRender/SkeletonCustom.h"
#include "../xrRender/LightTrack.h"
#include "../xrRender/dxRenderDeviceRender.h"
#include "../xrRender/dxWallMarkArray.h"
#include "../xrRender/dxUIShader.h"
#include "../xrRender/dxEnvironmentRender.h"
#include "../../xrCore/quark_memory_management.h"

#include "../xrRenderDX10/3DFluid/dx103DFluidManager.h"
#include "../xrRender/ShaderResourceTraits.h"

#include "../../xrCore/profiler.h"
#include "../../xrCore/ShaderSourceCRC.h"
#include "../../xrCore/job_system.h"

CRender RImplementation;

namespace
{
constexpr u32 kVideoMemoryPollIntervalMs = 2000;
constexpr u32 kVideoMemorySoftTrimCooldownMs = 30000;
constexpr u32 kVideoMemoryHardTrimCooldownMs = 10000;
constexpr double kVideoMemoryPressureEnter = 0.92;
constexpr double kVideoMemoryPressureExit = 0.85;
constexpr double kVideoMemoryHardPressure = 0.97;
constexpr u32 kMaxResourceCreationLanes = 4;

float bytes_to_megabytes(u64 bytes)
{
    return static_cast<float>(static_cast<double>(bytes) / (1024.0 * 1024.0));
}
} // namespace

//////////////////////////////////////////////////////////////////////////
class CGlow : public IRender_Glow
{
public:
	bool bActive;
public:
	CGlow() : bActive(false)
	{}

	virtual void set_active(bool b) { bActive = b; }
	virtual bool get_active() { return bActive; }

	virtual void set_position(const Fvector& P, const float eps = EPS_L)
	{}

	virtual void set_direction(const Fvector& D)
	{}

	virtual void set_radius(float R)
	{}

	virtual void set_texture(LPCSTR name)
	{}

	virtual void set_color(const Fcolor& C)
	{}

	virtual void set_color(float r, float g, float b)
	{}
};

bool CRender::is_sun()
{
	if (o.sunstatic) return FALSE;
	Fcolor sun_color = ((light*)Lights.sun_adapted._get())->color;
	return (ps_r2_ls_flags.test(R2FLAG_SUN) && (u_diffuse2s(sun_color.r, sun_color.g, sun_color.b) > EPS));
}

float r_dtex_range = 50.f;

// sqrt(cdist_sq) - R < range without the square root: a distance is never negative, so range + R <= 0 never matches.
ICF bool closer_than(float cdist_sq, float R, float range)
{
	const float reach = range + R;
	return reach > 0.f && cdist_sq < reach * reach;
}

//////////////////////////////////////////////////////////////////////////
ShaderElement* CRender::rimp_select_sh_dynamic(dxRender_Visual* pVisual, float cdist_sq)
{
	if (!pVisual)
		return nullptr;

	Shader* shader = pVisual->shader._get();
	if (!shader)
		return nullptr;

	int id = SE_R2_SHADOW;
	if (CRender::PHASE_NORMAL == RImplementation.phase)
	{
		id = closer_than(cdist_sq, pVisual->vis.sphere.R, r_dtex_range) ? SE_R2_NORMAL_HQ : SE_R2_NORMAL_LQ;
	}
	return shader->E[id]._get();
}

//////////////////////////////////////////////////////////////////////////
ShaderElement* CRender::rimp_select_sh_static(dxRender_Visual* pVisual, float cdist_sq)
{
	if (!pVisual)
		return nullptr;

	Shader* shader = pVisual->shader._get();
	if (!shader)
		return nullptr;

	int id = SE_R2_SHADOW;
	if (CRender::PHASE_NORMAL == RImplementation.phase)
	{
		ShaderElement* base_element = shader->E[SE_R2_NORMAL_HQ]._get();
		if (base_element && base_element->flags.isLandscape)
		{
			const float R = pVisual->vis.sphere.R;
			id = closer_than(cdist_sq, R, ps_ssfx_terrain_quality.x * 10) ? SE_R2_NORMAL_HQ : SE_R2_NORMAL_LQ;

			// Very low shader variation: sqrt(cdist_sq) - R > 240, a radius is never negative
			const float far_reach = 240.f + R;
			if (cdist_sq > far_reach * far_reach)
				id = 3;
		}
		else
		{
			id = closer_than(cdist_sq, pVisual->vis.sphere.R, r_dtex_range) ? SE_R2_NORMAL_HQ : SE_R2_NORMAL_LQ;
		}
	}
	return shader->E[id]._get();
}

static class cl_parallax : public R_constant_setup
{
	virtual void setup(R_constant* C)
	{
		float h = ps_r2_df_parallax_h;
		RCache.set_c(C, h, -h / 2.f, 1.f / r_dtex_range, 1.f / r_dtex_range);
	}
} binder_parallax;

static class cl_LOD : public R_constant_setup
{
	virtual void setup(R_constant* C)
	{
		RCache.LOD.set_LOD(C);
	}
} binder_LOD;

static class cl_pos_decompress_params : public R_constant_setup
{
	virtual void setup(R_constant* C)
	{
		float VertTan = -1.0f * tanf(deg2rad(Device.fFOV / 2.0f));
		float HorzTan = - VertTan / Device.fASPECT;

		RCache.set_c(C, HorzTan, VertTan, (2.0f * HorzTan) / (float)upscaler::width(),
		             (2.0f * VertTan) / (float)upscaler::height());
	}
} binder_pos_decompress_params;

static class cl_pos_decompress_params2 : public R_constant_setup
{
	virtual void setup(R_constant* C)
	{
		RCache.set_c(C, (float)upscaler::width(), (float)upscaler::height(), 1.0f / (float)upscaler::width(),
		             1.0f / (float)upscaler::height());
	}
} binder_pos_decompress_params2;

static class cl_water_intensity : public R_constant_setup
{
	virtual void setup(R_constant* C)
	{
		CEnvDescriptor& E = *g_pGamePersistent->Environment().CurrentEnv;
		float fValue = E.m_fWaterIntensity;
		RCache.set_c(C, fValue, fValue, fValue, 0);
	}
} binder_water_intensity;

#ifdef TREE_WIND_EFFECT
static class cl_tree_amplitude_intensity : public R_constant_setup
{
	virtual void setup(R_constant* C)
	{
		CEnvDescriptor& E = *g_pGamePersistent->Environment().CurrentEnv;
		float fValue = E.m_fTreeAmplitudeIntensity;
		RCache.set_c(C, fValue, fValue, fValue, 0);
	}
} binder_tree_amplitude_intensity;
#endif

static class cl_sun_shafts_intensity : public R_constant_setup
{
	virtual void setup(R_constant* C)
	{
		CEnvDescriptor& E = *g_pGamePersistent->Environment().CurrentEnv;
		float fValue = E.m_fSunShaftsIntensity;
		RCache.set_c(C, fValue, fValue, fValue, 0);
	}
} binder_sun_shafts_intensity;

static class cl_alpha_ref : public R_constant_setup
{
	virtual void setup(R_constant* C)
	{
		StateManager.BindAlphaRef(C);
	}
} binder_alpha_ref;

static class cl_meatchunks_stuff : public R_constant_setup
{
    virtual void setup(R_constant* C)
    {
        CEnvDescriptor& E = *g_pGamePersistent->Environment().CurrentEnv;
        float fValue1 = E.m_fHemiVibrance;
		float fValue2 = E.m_fHemiContrast;
		float fValue3 = E.m_fWetSurfaces;

        RCache.set_c(C, fValue1, fValue2, fValue3, 0);
    }
} binder_meatchunks_stuff;

extern ENGINE_API BOOL r2_sun_static;
extern ENGINE_API BOOL r2_advanced_pp; //	advanced post process and effects
//////////////////////////////////////////////////////////////////////////
// Just two static storage
void CRender::initialize_resource_policy()
{
    destroy_resource_policy();

    D3D11_FEATURE_DATA_THREADING threading = {};
    const HRESULT threading_result = HW.pDevice->CheckFeatureSupport(
        D3D11_FEATURE_THREADING, &threading, sizeof(threading));

    m_driverConcurrentCreates = SUCCEEDED(threading_result) && threading.DriverConcurrentCreates != FALSE;

    u32 worker_count = xr_jobs::worker_count();
    if (worker_count == 0)
        worker_count = CPU::ID.n_threads > 1 ? CPU::ID.n_threads - 1 : 1;

    m_resourceCreationLaneLimit = m_driverConcurrentCreates ?
        _min(worker_count, kMaxResourceCreationLanes) : 1u;

    if (m_driverConcurrentCreates)
    {
        const LONG worker_lanes = static_cast<LONG>(_max(1u, m_resourceCreationLaneLimit > 1 ? m_resourceCreationLaneLimit - 1 : 1u));
        m_resourceCreationSemaphore = CreateSemaphore(nullptr, worker_lanes, worker_lanes, nullptr);
        if (!m_resourceCreationSemaphore)
        {
            m_driverConcurrentCreates = false;
            m_resourceCreationLaneLimit = 1;
        }
    }

    Msg("* D3D11 resource creation policy: DriverConcurrentCreates=%s, lane limit=%u",
        m_driverConcurrentCreates ? "yes" : "no", m_resourceCreationLaneLimit);

    m_vramBudgetEnabled = strstr(Core.Params, "-novrambudget") == nullptr;
    if (!m_vramBudgetEnabled)
    {
        Msg("* DXGI video-memory budget monitoring disabled by -novrambudget");
        return;
    }

    IDXGIDevice* dxgi_device = nullptr;
    IDXGIAdapter* adapter = nullptr;

    if (SUCCEEDED(HW.pDevice->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi_device))) &&
        SUCCEEDED(dxgi_device->GetAdapter(&adapter)))
    {
        adapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&m_vramAdapter));
    }

    _RELEASE(adapter);
    _RELEASE(dxgi_device);

    if (!m_vramAdapter)
    {
        m_vramBudgetEnabled = false;
        Msg("* DXGI video-memory budget monitoring unavailable: IDXGIAdapter3 is not supported");
        return;
    }

    DXGI_QUERY_VIDEO_MEMORY_INFO info = {};
    if (SUCCEEDED(m_vramAdapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
    {
        m_vramBudget = info.Budget;
        m_vramUsage = info.CurrentUsage;
        dxRenderDeviceRender::Instance().Resources->SetVideoMemoryBudget(m_vramBudget, m_vramUsage);
        Msg("* DXGI local video memory: %.0f / %.0f MB",
            bytes_to_megabytes(m_vramUsage), bytes_to_megabytes(m_vramBudget));
    }

    m_vramNextPollTime = Device.dwTimeGlobal + kVideoMemoryPollIntervalMs;
}

void CRender::destroy_resource_policy(bool notify_resource_manager)
{
	// dxRenderDeviceRender::Instance() is a blind cast of Device.m_pRender, which is set to 0
	// in CRenderDevice::Destroy() (and is never created if the process exits during startup).
	// Dereferencing it then reads Resources at address 0x8 -> access violation, which is what
	// happened in ~CRender() at process exit. Only touch the resource manager when the render
	// device wrapper really exists.
	if (notify_resource_manager && Device.m_pRender)
	{
		if (CResourceManager* resources = dxRenderDeviceRender::Instance().Resources)
			resources->SetVideoMemoryBudget(0, 0);
	}
    _RELEASE(m_vramAdapter);
    if (m_resourceCreationSemaphore)
    {
        CloseHandle(m_resourceCreationSemaphore);
        m_resourceCreationSemaphore = nullptr;
    }
    m_driverConcurrentCreates = false;
    m_vramBudgetEnabled = false;
    m_vramPressure = false;
    m_resourceCreationLaneLimit = 1;
    m_vramNextPollTime = 0;
    m_vramNextTrimTime = 0;
    m_vramBudget = 0;
    m_vramUsage = 0;
}

bool CRender::acquire_worker_resource_creation_lane()
{
    if (!m_driverConcurrentCreates || !m_resourceCreationSemaphore)
        return false;
    return WaitForSingleObject(m_resourceCreationSemaphore, INFINITE) == WAIT_OBJECT_0;
}

void CRender::release_worker_resource_creation_lane()
{
    if (m_resourceCreationSemaphore)
        ReleaseSemaphore(m_resourceCreationSemaphore, 1, nullptr);
}

void CRender::trim_video_memory_caches(bool hard_pressure)
{
    // No Models->ClearPool here: game code keeps skeleton pointers to visuals it returned to the pool
    // (monster/IK animation caches) and relies on the pool living until the level is unloaded
    dxRenderDeviceRender::Instance().Resources->TrimWarmTextures(Device.dwTimeGlobal, true, hard_pressure);

    if (hard_pressure)
    {
        CResourceManager* resources = dxRenderDeviceRender::Instance().Resources;
        if (resources)
            resources->Evict();
    }

    DXGI_QUERY_VIDEO_MEMORY_INFO info = {};
    if (m_vramAdapter &&
        SUCCEEDED(m_vramAdapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
    {
        m_vramBudget = info.Budget;
        m_vramUsage = info.CurrentUsage;
        dxRenderDeviceRender::Instance().Resources->SetVideoMemoryBudget(m_vramBudget, m_vramUsage);
    }

    Msg("* VRAM pressure trim (%s): %.0f / %.0f MB",
        hard_pressure ? "hard" : "soft",
        bytes_to_megabytes(m_vramUsage), bytes_to_megabytes(m_vramBudget));
}

void CRender::update_video_memory_budget()
{
    if (!m_vramBudgetEnabled || !m_vramAdapter || !Device.b_is_Ready ||
        Device.dwTimeGlobal < m_vramNextPollTime)
        return;

    m_vramNextPollTime = Device.dwTimeGlobal + kVideoMemoryPollIntervalMs;

    DXGI_QUERY_VIDEO_MEMORY_INFO info = {};
    if (FAILED(m_vramAdapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
        return;

    m_vramBudget = info.Budget;
    m_vramUsage = info.CurrentUsage;
    dxRenderDeviceRender::Instance().Resources->SetVideoMemoryBudget(m_vramBudget, m_vramUsage);

    if (m_vramBudget == 0)
        return;

    const double pressure = static_cast<double>(m_vramUsage) / static_cast<double>(m_vramBudget);
    if (!m_vramPressure && pressure >= kVideoMemoryPressureEnter)
    {
        m_vramPressure = true;
        Msg("! VRAM budget pressure entered: %.1f%% (%.0f / %.0f MB)",
            pressure * 100.0, bytes_to_megabytes(m_vramUsage), bytes_to_megabytes(m_vramBudget));
    }
    else if (m_vramPressure && pressure <= kVideoMemoryPressureExit)
    {
        m_vramPressure = false;
        Msg("* VRAM budget pressure cleared: %.1f%% (%.0f / %.0f MB)",
            pressure * 100.0, bytes_to_megabytes(m_vramUsage), bytes_to_megabytes(m_vramBudget));
    }

    // Usage peaks transiently at the end of a level load (92% -> 53% within seconds);
    // trimming then retired the whole learned UI warm-up before the first frame.
    if (!m_vramPressure || Device.dwTimeGlobal < m_vramNextTrimTime || !g_loading_events.empty() ||
        load_screen_renderer.b_registered)
        return;

    const bool hard_pressure = pressure >= kVideoMemoryHardPressure;
    trim_video_memory_caches(hard_pressure);
    m_vramNextTrimTime = Device.dwTimeGlobal +
        (hard_pressure ? kVideoMemoryHardTrimCooldownMs : kVideoMemorySoftTrimCooldownMs);
}

void CRender::create()
{
	Device.seqFrame.Add(this,REG_PRIORITY_HIGH + 0x12345678);

	m_skinning = -1;
	m_MSAASample = -1;

	// hardware
	o.smapsize = 2048;
	o.mrt = (HW.Caps.raster.dwMRT_count >= 3);
	o.mrtmixdepth = (HW.Caps.raster.b_MRT_mixdepth);

	// Check for NULL render target support
	//	DX10 disabled
	//D3DFORMAT	nullrt	= (D3DFORMAT)MAKEFOURCC('N','U','L','L');
	//o.nullrt			= HW.support	(nullrt,			D3DRTYPE_SURFACE, D3DUSAGE_RENDERTARGET);
	o.nullrt = false;
	/*
	if (o.nullrt)		{
	Msg				("* NULLRT supported and used");
	};
	*/
	if (o.nullrt)
	{
		Msg("* NULLRT supported");

		//.	    _tzset			();
		//.		??? _strdate	( date, 128 );	???
		//.		??? if (date < 22-march-07)		
		if (0)
		{
			u32 device_id = HW.Caps.id_device;
			bool disable_nullrt = false;
			switch (device_id)
			{
			case 0x190:
			case 0x191:
			case 0x192:
			case 0x193:
			case 0x194:
			case 0x197:
			case 0x19D:
			case 0x19E:
				{
					disable_nullrt = true; //G80
					break;
				}
			case 0x400:
			case 0x401:
			case 0x402:
			case 0x403:
			case 0x404:
			case 0x405:
			case 0x40E:
			case 0x40F:
				{
					disable_nullrt = true; //G84
					break;
				}
			case 0x420:
			case 0x421:
			case 0x422:
			case 0x423:
			case 0x424:
			case 0x42D:
			case 0x42E:
			case 0x42F:
				{
					disable_nullrt = true; // G86
					break;
				}
			}
			if (disable_nullrt) o.nullrt = false;
		};
		if (o.nullrt) Msg("* ...and used");
	};

	// SMAP / DST
	o.HW_smap_FETCH4 = FALSE;
	//	DX10 disabled
	//o.HW_smap			= HW.support	(D3DFMT_D24X8,			D3DRTYPE_TEXTURE,D3DUSAGE_DEPTHSTENCIL);
	o.HW_smap = true;
	o.HW_smap_PCF = o.HW_smap;
	if (o.HW_smap)
	{
		//	For ATI it's much faster on DX10 to use D32F format
		if (HW.Caps.id_vendor == 0x1002)
			o.HW_smap_FORMAT = D3DFMT_D32F_LOCKABLE;
		else
			o.HW_smap_FORMAT = D3DFMT_D24X8;
		Msg("* HWDST/PCF supported and used");
	}

	//	DX10 disabled
	//o.fp16_filter		= HW.support	(D3DFMT_A16B16G16R16F,	D3DRTYPE_TEXTURE,D3DUSAGE_QUERY_FILTER);
	//o.fp16_blend		= HW.support	(D3DFMT_A16B16G16R16F,	D3DRTYPE_TEXTURE,D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING);
	o.fp16_filter = true;
	o.fp16_blend = true;

	// search for ATI formats
	if (!o.HW_smap && (0 == strstr(Core.Params, "-nodf24")))
	{
		o.HW_smap = HW.support((D3DFORMAT)(MAKEFOURCC('D', 'F', '2', '4')), D3DRTYPE_TEXTURE,D3DUSAGE_DEPTHSTENCIL);
		if (o.HW_smap)
		{
			o.HW_smap_FORMAT = MAKEFOURCC('D', 'F', '2', '4');
			o.HW_smap_PCF = FALSE;
			o.HW_smap_FETCH4 = TRUE;
		}
		Msg("* DF24/F4 supported and used [%X]", o.HW_smap_FORMAT);
	}

	// emulate ATI-R4xx series
	if (strstr(Core.Params, "-r4xx"))
	{
		o.mrtmixdepth = FALSE;
		o.HW_smap = FALSE;
		o.HW_smap_PCF = FALSE;
		o.fp16_filter = FALSE;
		o.fp16_blend = FALSE;
	}

	VERIFY2(o.mrt && (HW.Caps.raster.dwInstructions>=256), "Hardware doesn't meet minimum feature-level");
	if (o.mrtmixdepth) o.albedo_wo = FALSE;
	else if (o.fp16_blend) o.albedo_wo = FALSE;
	else o.albedo_wo = TRUE;

	// nvstencil on NV40 and up
	o.nvstencil = FALSE;
	//if ((HW.Caps.id_vendor==0x10DE)&&(HW.Caps.id_device>=0x40))	o.nvstencil = TRUE;
	if (strstr(Core.Params, "-nonvs")) o.nvstencil = FALSE;

	// nv-dbt
	//	DX10 disabled
	//o.nvdbt				= HW.support	((D3DFORMAT)MAKEFOURCC('N','V','D','B'), D3DRTYPE_SURFACE, 0);
	o.nvdbt = false;
	if (o.nvdbt) Msg("* NV-DBT supported and used");

	const bool force_no_ram_textures = strstr(Core.Params, "-noramtex") != nullptr;
	const bool force_ram_textures = strstr(Core.Params, "-ramtex") != nullptr;
	if (force_no_ram_textures && force_ram_textures)
		Msg("! Both -noramtex and -ramtex are present; -noramtex takes precedence");

	if (force_no_ram_textures)
		o.no_ram_textures = TRUE;
	else if (force_ram_textures)
		o.no_ram_textures = FALSE;
	else
		o.no_ram_textures = ps_r__common_flags.test(RFLAG_NO_RAM_TEXTURES);

	Msg("* RAM texture staging: %s (%s)",
		o.no_ram_textures ? "disabled" : "enabled",
		force_no_ram_textures ? "-noramtex" :
		force_ram_textures ? "-ramtex" : "renderer setting");

	initialize_resource_policy();

	// options (smap-pool-size)
	if (strstr(Core.Params, "-smap1536")) o.smapsize = 1536;
	if (strstr(Core.Params, "-smap2048")) o.smapsize = 2048;
	if (strstr(Core.Params, "-smap2560")) o.smapsize = 2560;
	if (strstr(Core.Params, "-smap3072")) o.smapsize = 3072;
	if (strstr(Core.Params, "-smap4096")) o.smapsize = 4096;

	// gloss
	char* g = strstr(Core.Params, "-gloss ");
	o.forcegloss = g ? TRUE : FALSE;
	if (g)
	{
		o.forcegloss_v = float(atoi(g + xr_strlen("-gloss "))) / 255.f;
	}

	// options
	o.bug = (strstr(Core.Params, "-bug")) ? TRUE : FALSE;
	o.sunfilter = (strstr(Core.Params, "-sunfilter")) ? TRUE : FALSE;
	//.	o.sunstatic			= (strstr(Core.Params,"-sunstatic"))?	TRUE	:FALSE	;
	o.sunstatic = r2_sun_static;
	o.advancedpp = r2_advanced_pp;
	o.volumetricfog = ps_r2_ls_flags.test(R3FLAG_VOLUMETRIC_SMOKE);
	o.sjitter = (strstr(Core.Params, "-sjitter")) ? TRUE : FALSE;
	o.depth16 = (strstr(Core.Params, "-depth16")) ? TRUE : FALSE;
	if (strstr(Core.Params, "-noshadows") || strstr(Core.Params, "-r4_dev"))
		o.noshadows = TRUE;
	else
		o.noshadows = FALSE;
	o.Tshadows = (strstr(Core.Params, "-tsh")) ? TRUE : FALSE;

	o.distortion_enabled = (strstr(Core.Params, "-nodistort")) ? FALSE : TRUE;
	o.distortion = o.distortion_enabled;
	o.disasm = (strstr(Core.Params, "-disasm")) ? TRUE : FALSE;
	o.forceskinw = (strstr(Core.Params, "-skinw")) ? TRUE : FALSE;

	o.ssao_blur_on = ps_r2_ls_flags_ext.test(R2FLAGEXT_SSAO_BLUR) && (ps_r_ssao != 0);
	o.ssao_opt_data = ps_r2_ls_flags_ext.test(R2FLAGEXT_SSAO_OPT_DATA) && (ps_r_ssao != 0);
	o.ssao_half_data = ps_r2_ls_flags_ext.test(R2FLAGEXT_SSAO_HALF_DATA) && o.ssao_opt_data && (ps_r_ssao != 0);
	o.ssao_hdao = ps_r2_ls_flags_ext.test(R2FLAGEXT_SSAO_HDAO) && (ps_r_ssao != 0);
	o.ssao_hbao = !o.ssao_hdao && ps_r2_ls_flags_ext.test(R2FLAGEXT_SSAO_HBAO) && (ps_r_ssao != 0);

	//	TODO: fix hbao shader to allow to perform per-subsample effect!
	o.hbao_vectorized = false;
	if (o.ssao_hbao)
	{
		if (HW.Caps.id_vendor == 0x1002)
			o.hbao_vectorized = true;
		o.ssao_opt_data = true;
	}

	if (o.ssao_hdao)
		o.ssao_opt_data = false;

	o.dx10_sm4_1 = ps_r2_ls_flags.test((u32)R3FLAG_USE_DX10_1);

	// HDR10
	o.dx11_hdr10 = !!ps_r4_hdr10_on;

	//	MSAA option dependencies
	o.dx10_msaa = ps_r3_msaa && !o.dx11_hdr10;
	o.dx10_msaa_samples = o.dx11_hdr10 ? 1 : (1 << ps_r3_msaa);

	o.dx10_msaa_opt = o.dx10_msaa;

	//o.dx10_msaa_hybrid	= ps_r2_ls_flags.test(R3FLAG_MSAA_HYBRID);
	o.dx10_msaa_hybrid = false;

	//	Allow alpha test MSAA for DX10.0

	//o.dx10_msaa_alphatest= ps_r2_ls_flags.test((u32)R3FLAG_MSAA_ALPHATEST);
	//o.dx10_msaa_alphatest= o.dx10_msaa_alphatest && o.dx10_msaa;

	//o.dx10_msaa_alphatest_atoc= (o.dx10_msaa_alphatest && !o.dx10_msaa_opt && !o.dx10_msaa_hybrid);

	o.dx10_msaa_alphatest = 0;
	if (o.dx10_msaa)
	{
		if (o.dx10_msaa_opt || o.dx10_msaa_hybrid)
		{
			if (ps_r3_msaa_atest == 1)
				o.dx10_msaa_alphatest = MSAA_ATEST_DX10_1_ATOC;
			else if (ps_r3_msaa_atest == 2)
				o.dx10_msaa_alphatest = MSAA_ATEST_DX10_1_NATIVE;
		}
		else
		{
			if (ps_r3_msaa_atest)
				o.dx10_msaa_alphatest = MSAA_ATEST_DX10_0_ATOC;
		}
	}

	o.dx10_minmax_sm = ps_r3_minmax_sm;
	o.dx10_minmax_sm_screenarea_threshold = 1600 * 1200;

	o.dx11_enable_tessellation = ps_r2_ls_flags_ext.test(R2FLAGEXT_ENABLE_TESSELLATION);

	if (o.dx10_minmax_sm == MMSM_AUTODETECT)
	{
		o.dx10_minmax_sm = MMSM_OFF;

		//	AMD device
		if (HW.Caps.id_vendor == 0x1002)
		{
			if (ps_r_sun_quality >= 3)
				o.dx10_minmax_sm = MMSM_AUTO;
			else if (ps_r_sun_shafts >= 2)
			{
				o.dx10_minmax_sm = MMSM_AUTODETECT;
				//	Check resolution in runtime in use_minmax_sm_this_frame
				o.dx10_minmax_sm_screenarea_threshold = 1600 * 1200;
			}
		}

		//	NVidia boards
		if (HW.Caps.id_vendor == 0x10DE)
		{
			if ((ps_r_sun_shafts >= 2))
			{
				o.dx10_minmax_sm = MMSM_AUTODETECT;
				//	Check resolution in runtime in use_minmax_sm_this_frame
				o.dx10_minmax_sm_screenarea_threshold = 1280 * 1024;
			}
		}
	}

	// Check if SSS shaders exist
	string_path fn;
	o.ssfx_core = FS.exist(fn, "$game_shaders$", "r3\\screenspace_common", ".h") ? 1 : 0;
	o.ssfx_pos_upscale = o.ssfx_core &&
		FS.exist(fn, "$game_shaders$", "r3\\ssfx_upscale_pos", ".ps") &&
		FS.exist(fn, "$game_shaders$", "r3\\ssfx_upscale_pos_pack", ".ps");
	o.ssfx_rain = FS.exist(fn, "$game_shaders$", "r3\\effects_rain_splash", ".ps") ? 1 : 0;
	o.ssfx_blood = FS.exist(fn, "$game_shaders$", "r3\\effects_wallmark_blood", ".ps") ? 1 : 0;
	o.ssfx_branches = FS.exist(fn, "$game_shaders$", "r3\\deffer_tree_branch_aref_bump-hq", ".ps") ? 1 : 0;
	o.ssfx_hud_raindrops = FS.exist(fn, "$game_shaders$", "r3\\deffer_base_hud_bump", ".ps") ? 1 : 0;
	o.ssfx_ssr = FS.exist(fn, "$game_shaders$", "r3\\ssfx_ssr", ".ps") ? 1 : 0;
	o.ssfx_terrain = FS.exist(fn, "$game_shaders$", "r3\\deffer_terrain_high_flat_d", ".ps") ? 1 : 0;
	o.ssfx_volumetric = FS.exist(fn, "$game_shaders$", "r3\\ssfx_volumetric_blur", ".ps") ? 1 : 0;
	o.ssfx_water = FS.exist(fn, "$game_shaders$", "r3\\ssfx_water", ".ps") ? 1 : 0;
	o.ssfx_wave_build = o.ssfx_water && FS.exist(fn, "$game_shaders$", "r3\\ssfx_water_waves_build.ps");
	o.ssfx_ripples = FS.exist(fn, "$game_shaders$", "r3\\ssfx_rain_ripples.ps") &&
		FS.exist(fn, "$game_shaders$", "r3\\ssfx_rain_ripples_build.ps");
	o.ssfx_special_pos = FS.exist(fn, "$game_shaders$", "r3\\ssfx_special_pos.s") != nullptr;
	o.ssfx_terrain_build = o.ssfx_terrain && FS.exist(fn, "$game_shaders$", "r3\\ssfx_terrain_build.ps");
	o.ssfx_ao = FS.exist(fn, "$game_shaders$", "r3\\ssfx_ao", ".ps") ? 1 : 0;
	o.ssfx_il = FS.exist(fn, "$game_shaders$", "r3\\ssfx_il", ".ps") ? 1 : 0;
	o.ssfx_sss = FS.exist(fn, "$game_shaders$", "r3\\ssfx_sss", ".ps") ? 1 : 0;
	o.ssfx_bloom = FS.exist(fn, "$game_shaders$", "r3\\ssfx_bloom", ".ps") ? 1 : 0;
	o.ssfx_taa = FS.exist(fn, "$game_shaders$", "r3\\ssfx_taa", ".ps") ? 1 : 0;
	o.ssfx_fog = FS.exist(fn, "$game_shaders$", "r3\\ssfx_fog_scattering", ".ps") ? 1 : 0;
	o.ssfx_motionblur = FS.exist(fn, "$game_shaders$", "r3\\ssfx_motion_blur", ".ps") ? 1 : 0;
	o.ssfx_motionvectors = FS.exist(fn, "$game_shaders$", "r3\\screenspace_mvectors", ".h") ? 1 : 0;
	o.ssfx_glass = FS.exist(fn, "$game_shaders$", "r3\\ssfx_glass", ".ps") ? 1 : 0; 

	// Hardware MSAA multiplies every deferred target, including the 64-bit
	// position/normal buffer. Running it together with the temporal AA pass
	// pays that bandwidth and the per-sample lighting cost twice for the same
	// frame. Keep the established non-MSAA deferred path and shader contract;
	// only select it automatically when TAA is actually active. "legacy"
	// remains an exact compatibility fallback for shader packs that explicitly
	// require simultaneous TAA and hardware MSAA.
	if (ps_r4_gbuffer_msaa_opt && o.dx10_msaa && o.ssfx_taa && ps_ssfx_taa.x > 0.0f)
	{
		const u32 requested_samples = o.dx10_msaa_samples;

		o.dx10_msaa = FALSE;
		o.dx10_msaa_samples = 1;
		o.dx10_msaa_opt = FALSE;
		o.dx10_msaa_hybrid = FALSE;
		o.dx10_msaa_alphatest = MSAA_ATEST_NONE;

		Msg("* G-buffer bandwidth: TAA active, redundant hardware MSAA %ux disabled "
			"(primary MRT write footprint %u -> 12 bytes/pixel before overdraw)",
			requested_samples, 12u * requested_samples);
	}

	Msg("- SSS water waves build %u, rain ripples %u, terrain build %u, special position %u",
		o.ssfx_wave_build, o.ssfx_ripples, o.ssfx_terrain_build, o.ssfx_special_pos);
	Msg("- SSS CORE INSTALLED %i", o.ssfx_core);
	Msg("- SSS position/heat reconstruction %u", o.ssfx_pos_upscale);
	Msg("- SSS HUD SHADER INSTALLED %i", o.ssfx_hud_raindrops);
	Msg("- SSS MOTION VECTORS SHADER INSTALLED %i", o.ssfx_motionvectors);
	Msg("- SSS RAIN SHADER INSTALLED %i", o.ssfx_rain);
	Msg("- SSS BLOOD SHADER INSTALLED %i", o.ssfx_blood);
	Msg("- SSS BRANCHES SHADER INSTALLED %i", o.ssfx_branches);
	Msg("- SSS SSR SHADER INSTALLED %i", o.ssfx_ssr);
	Msg("- SSS TERRAIN SHADER INSTALLED %i", o.ssfx_terrain);
	Msg("- SSS VOLUMETRIC SHADER INSTALLED %i", o.ssfx_volumetric);
	Msg("- SSS WATER SHADER INSTALLED %i", o.ssfx_water);
	Msg("- SSS AO SHADER INSTALLED %i", o.ssfx_ao);
	Msg("- SSS IL SHADER INSTALLED %i", o.ssfx_il);
	Msg("- SSS SSS SHADER INSTALLED %i", o.ssfx_sss);
	Msg("- SSS BLOOM SHADER INSTALLED %i", o.ssfx_bloom);
	Msg("- SSS FOG SHADER INSTALLED %i", o.ssfx_fog);
	Msg("- SSS GLASS SHADER INSTALLED %i", o.ssfx_glass);
	Msg("- SSS MOTION BLUR SHADER INSTALLED %i", o.ssfx_motionblur);
	Msg("- SSS TAA SHADER INSTALLED %i", o.ssfx_taa);

	// constants
	CResourceManager* RM = dxRenderDeviceRender::Instance().Resources;
	RM->RegisterConstantSetup("parallax", &binder_parallax);
	RM->RegisterConstantSetup("water_intensity", &binder_water_intensity);
	RM->RegisterConstantSetup("sun_shafts_intensity", &binder_sun_shafts_intensity);
	RM->RegisterConstantSetup("m_AlphaRef", &binder_alpha_ref);
	RM->RegisterConstantSetup("pos_decompression_params", &binder_pos_decompress_params);
	RM->RegisterConstantSetup("pos_decompression_params2", &binder_pos_decompress_params2);
	RM->RegisterConstantSetup("triLOD", &binder_LOD);
	RM->RegisterConstantSetup("hmodel_stuff", &binder_meatchunks_stuff);

	c_lmaterial = "L_material";
	c_sbase = "s_base";

	m_bMakeAsyncSS = false;

	Target = xr_new<CRenderTarget>(); // Main target

	Models = xr_new<CModelPool>();
	PSLibrary.OnCreate();
	HWOCC.occq_create(occq_size);

	rmNormal();
	marker = 0;
	D3D_QUERY_DESC qdesc;
	qdesc.MiscFlags = 0;
	qdesc.Query = D3D_QUERY_EVENT;
	ZeroMemory(q_sync_point, sizeof(q_sync_point));
	//R_CHK						(HW.pDevice->CreateQuery(&qdesc,&q_sync_point[0]));
	//R_CHK						(HW.pDevice->CreateQuery(&qdesc,&q_sync_point[1]));
	//	Prevent error on first get data
	//q_sync_point[0]->End();
	//q_sync_point[1]->End();
	//R_CHK						(HW.pDevice->CreateQuery(D3DQUERYTYPE_EVENT,&q_sync_point[0]));
	//R_CHK						(HW.pDevice->CreateQuery(D3DQUERYTYPE_EVENT,&q_sync_point[1]));
	for (u32 i = 0; i < HW.Caps.iGPUNum; ++i)
		R_CHK(HW.pDevice->CreateQuery(&qdesc,&q_sync_point[i]));
	HW.pContext->End(q_sync_point[0]);

	::PortalTraverser.initialize();
	FluidManager.Initialize(70, 70, 70);
	//	FluidManager.Initialize( 100, 100, 100 );
	FluidManager.SetScreenSize(upscaler::render_width(), upscaler::render_height());
}

void CRender::destroy()
{
	// Preparation uses the resource-creation semaphore and the live device.
	// Join before closing either, including background HUD requests.
	if (Models)
		Models->FinishLevelPrefetch();
	texture_transcode_stop();
	destroy_resource_policy();
	m_bMakeAsyncSS = false;
	FluidManager.Destroy();
	::PortalTraverser.destroy();
	//_RELEASE					(q_sync_point[1]);
	//_RELEASE					(q_sync_point[0]);
	for (u32 i = 0; i < HW.Caps.iGPUNum; ++i)
	_RELEASE(q_sync_point[i]);

	HWOCC.occq_destroy();
	xr_delete(Models);
	xr_delete(Target);
	PSLibrary.OnDestroy();
	Device.seqFrame.Remove(this);
	r_dsgraph_destroy();
}

void CRender::reset_begin()
{
	// No worker may still publish a texture while reset replaces resources or
	// closes the resource-creation semaphore. No renderer lock is held here.
	if (Models)
		Models->FinishLevelPrefetch();
	// Cached static pass packets hold raw renderer-resource pointers. Drop them
	// before any device/resource reset can replace those objects.
	r_dsgraph_static_packet_cache_clear();
	if (g_pGamePersistent)
		g_pGamePersistent->InvalidateGrassFrameState();
	if (Details)
		Details->ResetFrameState();
	destroy_resource_policy();

	// Update incremental shadowmap-visibility solver
	// BUG-ID: 10646
	{
		u32 it = 0;
		for (it = 0; it < Lights_LastFrame.size(); it++)
		{
			if (0 == Lights_LastFrame[it]) continue ;
			try
			{
				Lights_LastFrame[it]->svis.resetoccq();
			}
			catch (...)
			{
				Msg("! Failed to flush-OCCq on light [%d] %X", it, *(u32*)(&Lights_LastFrame[it]));
			}
		}
		Lights_LastFrame.clear_and_reserve();
	}

	//AVO: let's reload details while changed details options on vid_restart
	if (b_loaded && ((dm_current_size != dm_size) || (ps_r__Detail_density != ps_current_detail_density) || (
		ps_r__Detail_height != ps_current_detail_height)))
	{
		Details->Unload();
		xr_delete(Details);
	}
	//-AVO

	// The shadow cache page is recreated with the render target.
	smap_cache_invalidate();
	xr_delete(Target);
	HWOCC.occq_destroy();
	//_RELEASE					(q_sync_point[1]);
	//_RELEASE					(q_sync_point[0]);
	for (u32 i = 0; i < HW.Caps.iGPUNum; ++i)
	_RELEASE(q_sync_point[i]);
}

void CRender::reset_end()
{
	initialize_resource_policy();

	D3D_QUERY_DESC qdesc;
	qdesc.MiscFlags = 0;
	qdesc.Query = D3D_QUERY_EVENT;
	//R_CHK						(HW.pDevice->CreateQuery(&qdesc,&q_sync_point[0]));
	//R_CHK						(HW.pDevice->CreateQuery(&qdesc,&q_sync_point[1]));
	for (u32 i = 0; i < HW.Caps.iGPUNum; ++i)
		R_CHK(HW.pDevice->CreateQuery(&qdesc,&q_sync_point[i]));
	//	Prevent error on first get data
	HW.pContext->End(q_sync_point[0]);
	//q_sync_point[1]->End();
	//R_CHK						(HW.pDevice->CreateQuery(D3DQUERYTYPE_EVENT,&q_sync_point[0]));
	//R_CHK						(HW.pDevice->CreateQuery(D3DQUERYTYPE_EVENT,&q_sync_point[1]));
	HWOCC.occq_create(occq_size);

	// The shaders of the targets and of the grass are not skinned. The option a model load leaves behind gave them other
	// macros and shader cache names: the first vid_restart of a session compiled ~110 shaders again (4.5 of its 4.8 s).
	const s32 skinning = m_skinning;
	m_skinning = -1;
	Target = xr_new<CRenderTarget>();
	if (b_loaded)
		Target->load_level_shaders();

	//AVO: let's reload details while changed details options on vid_restart
	if (b_loaded && ((dm_current_size != dm_size) || (ps_r__Detail_density != ps_current_detail_density) || (
		ps_r__Detail_height != ps_current_detail_height)))
	{
		Details = xr_new<CDetailManager>();
		Details->Load();
	}
	//-AVO
	m_skinning = skinning;

	FluidManager.SetScreenSize(upscaler::render_width(), upscaler::render_height());

	// Set this flag true to skip the first render frame,
	// that some data is not ready in the first frame (for example device camera position)
	m_bFirstFrameAfterReset = true;
}

/*
void CRender::OnFrame()
{
Models->DeleteQueue			();
if (ps_r2_ls_flags.test(R2FLAG_EXP_MT_CALC))	{
Device.seqParallel.insert	(Device.seqParallel.begin(),
fastdelegate::FastDelegate0<>(&HOM,&CHOM::MT_RENDER));
}
}*/
static void maintain_system_memory()
{
	if (!quark_memory::enabled())
		return;

	const bool pressure = RImplementation.system_memory_pressure();
	if (!g_pGamePersistent || !g_loading_events.empty() ||
		load_screen_renderer.b_registered || Device.dwPrecacheFrame)
		return;

	const u64 now = GetTickCount64();
	static u64 next_trim = now + quark_memory::inactive_weather_idle_ms;
	static u64 next_warm_trim = 0;
	static bool was_under_pressure = false;
	if (pressure != was_under_pressure)
	{
		next_trim = pressure ? now : now + quark_memory::inactive_weather_idle_ms;
		next_warm_trim = now;
		was_under_pressure = pressure;
	}

	if (pressure && now >= next_warm_trim)
	{
		next_warm_trim = now + quark_memory::pressure_poll_interval_ms;
		dxRenderDeviceRender::Instance().Resources->TrimWarmTextures(Device.dwTimeGlobal, true, true);
	}

	if (now < next_trim)
		return;

	// The previous frame jobs have joined and the next render has not borrowed these textures yet.
	const u32 batch = pressure ? 32 : 8;
	const u32 released = dxEnvironmentRender::TrimWeatherTextures(g_pGamePersistent->Environment(), batch,
		pressure ? 0u : quark_memory::inactive_weather_idle_ms, quark_memory::active_weather_idle_ms(pressure));
	if (pressure && released)
		Msg("* [Quark Memory Management] pressure: released %u unused weather descriptors", released);
	if (pressure)
		next_trim = now + (released == batch ? 250 : quark_memory::pressure_poll_interval_ms);
	else
		next_trim = now + (released == batch ? 500 : quark_memory::inactive_weather_idle_ms);
}

void CRender::OnFrame()
{
	PROF_EVENT("CRender::OnFrame()");
	Models->DeleteQueue();
	Models->ProcessAsyncFinalization(static_cast<u32>(_max(0, psModelFinalizeBudgetMs)), false);
	update_video_memory_budget();
	maintain_system_memory();

	if ((Device.dwFrame % 200) == 0)
	{
		TrimCachedUIShaders(Device.dwFrame, 1800, 8);
		if (g_loading_events.empty())
			dxRenderDeviceRender::Instance().Resources->TrimWarmTextures(Device.dwTimeGlobal,
				m_vramPressure, m_vramBudget && static_cast<double>(m_vramUsage) / m_vramBudget >= kVideoMemoryHardPressure);
	}
	if (ps_r2_ls_flags.test(R2FLAG_EXP_MT_CALC))
	{
		// HOM and detail visibility use separate state and can be calculated in
		// parallel before the legacy sequential secondary lane.
		if (Details)
			Device.add_to_seq_parallel_independent(
				fastdelegate::FastDelegate0<>(Details, &CDetailManager::MT_CALC));

		Device.add_to_seq_parallel_independent(
			fastdelegate::FastDelegate0<>(&HOM, &CHOM::MT_RENDER));
	}

	if (Details)
		g_pGamePersistent->GrassBendersUpdateAnimations();
}

// Particles
void CRender::ExportParticles()
{
	Msg("Export particles with R4");
	PSLibrary.Reload();
	PSLibrary.Save2();
}

void CRender::ImportParticles()
{
	Msg("Import particles with R4");
	PSLibrary.OnDestroy();
	PSLibrary.Load2();
	PSLibrary.Save();
	PSLibrary.Reload();
}

// Implementation
IRender_ObjectSpecific* CRender::ros_create(IRenderable* parent) { return xr_new<CROS_impl>(); }
void CRender::ros_destroy(IRender_ObjectSpecific* & p) { xr_delete(p); }
IRenderVisual* CRender::model_Create(LPCSTR name, IReader* data) { RDEVICE.WaitSceneRendered(); return Models->Create(name, data); }
IRenderVisual* CRender::model_CreateChild(LPCSTR name, IReader* data) { RDEVICE.WaitSceneRendered(); return Models->CreateChild(name, data); }
IRenderVisual* CRender::model_Duplicate(IRenderVisual* V) { RDEVICE.WaitSceneRendered(); return Models->Instance_Duplicate((dxRender_Visual*)V); }

void CRender::model_Delete(IRenderVisual* & V, BOOL bDiscard)
{
	RDEVICE.WaitSceneRendered();
	dxRender_Visual* pVisual = (dxRender_Visual*)V;
	Models->Delete(pVisual, bDiscard);
	V = 0;
}

IRender_DetailModel* CRender::model_CreateDM(IReader* F)
{
	CDetail* D = xr_new<CDetail>();
	D->Load(F);
	return D;
}

void CRender::model_Delete(IRender_DetailModel* & F)
{
	if (F)
	{
		CDetail* D = (CDetail*)F;
		D->Unload();
		xr_delete(D);
		F = NULL;
	}
}

IRenderVisual* CRender::model_CreatePE(LPCSTR name)
{
	PS::CPEDef* SE = PSLibrary.FindPED(name);
	R_ASSERT3(SE, "Particle effect doesn't exist", name);
	return Models->CreatePE(SE);
}

IRenderVisual* CRender::model_CreateParticles(LPCSTR name)
{
	RDEVICE.WaitSceneRendered();
	PS::CPEDef* SE = PSLibrary.FindPED(name);
	if (SE) return Models->CreatePE(SE);
	else
	{
		PS::CPGDef* SG = PSLibrary.FindPGD(name);
		R_ASSERT3(SG, "Particle effect or group doesn't exist", name);
		return Models->CreatePG(SG);
	}
}

void CRender::models_Prefetch() { Models->Prefetch(); }
void CRender::models_PrefetchOne(LPCSTR name, bool assert) { Models->Prefetch_One(name, assert); }
void CRender::models_PrepareHud(LPCSTR name, bool imminent) { Models->PrepareHudModel(name, imminent); }
void CRender::models_Clear(BOOL b_complete) { Models->ClearPool(b_complete); }
bool CRender::models_Exists(LPCSTR name) { return Models->Exists(name); }

ref_shader CRender::getShader(int id)
{
	VERIFY(id<int(Shaders.size()));
	return Shaders[id];
}

IRender_Portal* CRender::getPortal(int id)
{
	VERIFY(id<int(Portals.size()));
	return Portals[id];
}

IRender_Sector* CRender::getSector(int id)
{
	VERIFY(id<int(Sectors.size()));
	return Sectors[id];
}

IRender_Sector* CRender::getSectorActive() { return pLastSector; }

IRenderVisual* CRender::getVisual(int id)
{
	VERIFY(id<int(Visuals.size()));
	return Visuals[id];
}

D3DVERTEXELEMENT9* CRender::getVB_Format(int id, BOOL _alt)
{
	if (_alt)
	{
		VERIFY(id<int(xDC.size()));
		return xDC[id].begin();
	}
	else
	{
		VERIFY(id<int(nDC.size()));
		return nDC[id].begin();
	}
}

ID3DVertexBuffer* CRender::getVB(int id, BOOL _alt)
{
	if (_alt)
	{
		VERIFY(id<int(xVB.size()));
		return xVB[id];
	}
	else
	{
		VERIFY(id<int(nVB.size()));
		return nVB[id];
	}
}

ID3DIndexBuffer* CRender::getIB(int id, BOOL _alt)
{
	if (_alt)
	{
		VERIFY(id<int(xIB.size()));
		return xIB[id];
	}
	else
	{
		VERIFY(id<int(nIB.size()));
		return nIB[id];
	}
}

FSlideWindowItem* CRender::getSWI(int id)
{
	VERIFY(id<int(SWIs.size()));
	return &SWIs[id];
}

IRender_Target* CRender::getTarget() { return Target; }

IRender_Light* CRender::light_create() { RDEVICE.WaitSceneRendered(); return Lights.Create(); }
IRender_Glow* CRender::glow_create() { RDEVICE.WaitSceneRendered(); return xr_new<CGlow>(); }

void CRender::flush() { r_dsgraph_render_graph(0); }

BOOL CRender::occ_visible(vis_data& P) { return HOM.visible(P); }
BOOL CRender::occ_visible(sPoly& P) { return HOM.visible(P); }
BOOL CRender::occ_visible(Fbox& P) { return HOM.visible(P); }

void CRender::add_Visual(IRenderVisual* V)
{
	add_leafs_Dynamic((dxRender_Visual*)V);
}
void CRender::add_Geometry(IRenderVisual* V) { add_Static((dxRender_Visual*)V, View->getMask()); }

namespace
{
struct SRenderParallelBatch
{
	CRender* render;
	void (CRender::*work)(u32);
	u32 count;
	mt_tasks::task task;
	// Claimed by every lane; keep it off the line of the read-only fields.
	__declspec(align(64)) volatile LONG next;
};

void render_parallel_lane(void* raw)
{
	SRenderParallelBatch& batch = *static_cast<SRenderParallelBatch*>(raw);
	mt_tasks::lane_time time(batch.task);
	for (;;)
	{
		const LONG index = InterlockedIncrement(&batch.next) - 1;
		if (index < 0 || static_cast<u32>(index) >= batch.count)
			return;
		(batch.render->*batch.work)(static_cast<u32>(index));
	}
}
}

void CRender::run_parallel(u32 count, void (CRender::*work)(u32), mt_tasks::task task)
{
	SRenderParallelBatch batch = {this, work, count, task, 0};
	xr_jobs::task_group group;
	// The main thread waits for the batch anyway, so it takes items as well. Lanes are
	// capped by physical cores like the particle render jobs.
	const u32 lanes = mt_tasks::on(task) ?
		_min(count, _min(_max(1u, u32(CPU::ID.n_cores)), xr_jobs::available_thread_count())) : 1;
	mt_tasks::lanes(task, lanes);
	if (lanes > 1)
		xr_jobs::submit_many(&render_parallel_lane, &batch, lanes - 1, &group, xr_jobs::priority::high);
	render_parallel_lane(&batch);
	// The frame job may hold the workers and wait for this render: the render runs the lanes nobody took itself.
	xr_jobs::wait_own(group);
}

// demonized: add user defined rotation to wallmark
void CRender::add_StaticWallmark(ref_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* verts, float ttl, bool ignore_opt, bool random_rotation)
{
	add_StaticWallmark(S, P, s, T, verts, ttl, ignore_opt, random_rotation ? ::Random.randF(-20.f, 20.f) : 0.f);
}

void CRender::add_StaticWallmark(ref_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* verts, float ttl, bool ignore_opt, float rotation)
{
	if (T->suppress_wm) return;
	VERIFY2(_valid(P) && _valid(s) && T && verts && (s > EPS_L), "Invalid static wallmark params");
	Wallmarks->AddStaticWallmark(T, verts, P, &*S, s, ttl, ignore_opt, rotation);
}

void CRender::add_StaticWallmark(IWallMarkArray* pArray, const Fvector& P, float s, CDB::TRI* T, Fvector* V, float ttl, bool ignore_opt, bool random_rotation)
{
	add_StaticWallmark(pArray, P, s, T, V, ttl, ignore_opt, random_rotation ? ::Random.randF(-20.f, 20.f) : 0.f);
}

void CRender::add_StaticWallmark(IWallMarkArray* pArray, const Fvector& P, float s, CDB::TRI* T, Fvector* V, float ttl, bool ignore_opt, float rotation)
{
	dxWallMarkArray* pWMA = (dxWallMarkArray*)pArray;
	ref_shader* pShader = pWMA->dxGenerateWallmark();
	if (pShader) add_StaticWallmark(*pShader, P, s, T, V, ttl, ignore_opt, rotation);
}

void CRender::add_StaticWallmark(const wm_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V)
{
	dxUIShader* pShader = (dxUIShader*)&*S;
	add_StaticWallmark(pShader->hShader, P, s, T, V, 0.0f, false, true);
}

void CRender::clear_static_wallmarks()
{
	Wallmarks->clear();
}

void CRender::add_SkeletonWallmark(intrusive_ptr<CSkeletonWallmark> wm)
{
	Wallmarks->AddSkeletonWallmark(wm);
}

void CRender::add_SkeletonWallmark(const Fmatrix* xf, CKinematics* obj, ref_shader& sh, const Fvector& start,
                                   const Fvector& dir, float size, float ttl, bool ignore_opt)
{
	Wallmarks->AddSkeletonWallmark(xf, obj, sh, start, dir, size, ttl, ignore_opt);
}

void CRender::add_SkeletonWallmark(const Fmatrix* xf, IKinematics* obj, IWallMarkArray* pArray, const Fvector& start,
                                   const Fvector& dir, float size, float ttl, bool ignore_opt)
{
	dxWallMarkArray* pWMA = (dxWallMarkArray *)pArray;
	ref_shader* pShader = pWMA->dxGenerateWallmark();
	if (pShader) add_SkeletonWallmark(xf, (CKinematics*)obj, *pShader, start, dir, size, ttl, ignore_opt);
}

void CRender::add_Occluder(Fbox2& bb_screenspace)
{
	HOM.occlude(bb_screenspace);
}

void CRender::set_Object(IRenderable* O)
{
	val_pObject = O;
}

void CRender::rmNear()
{
	IRender_Target* T = getTarget();
	D3D_VIEWPORT VP = {0, 0, (float)T->get_width(), (float)T->get_height(), 0, 0.02f};

	HW.pContext->RSSetViewports(1, &VP);
	//CHK_DX				(HW.pDevice->SetViewport(&VP));
}

void CRender::rmFar()
{
	IRender_Target* T = getTarget();
	D3D_VIEWPORT VP = {0, 0, (float)T->get_width(), (float)T->get_height(), 0.99999f, 1.f};

	HW.pContext->RSSetViewports(1, &VP);
	//CHK_DX				(HW.pDevice->SetViewport(&VP));
}

void CRender::rmNormal()
{
	IRender_Target* T = getTarget();
	D3D_VIEWPORT VP = {0, 0, (float)T->get_width(), (float)T->get_height(), 0, 1.f};

	HW.pContext->RSSetViewports(1, &VP);
	//CHK_DX				(HW.pDevice->SetViewport(&VP));
}

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////
CRender::CRender()
	: m_bFirstFrameAfterReset(false),
	  m_driverConcurrentCreates(false),
	  m_resourceCreationSemaphore(nullptr),
	  m_vramBudgetEnabled(false),
	  m_vramPressure(false),
	  m_resourceCreationLaneLimit(1),
	  m_vramNextPollTime(0),
	  m_vramNextTrimTime(0),
	  m_vramBudget(0),
	  m_vramUsage(0),
	  m_vramAdapter(nullptr)
{
	m_staticVisibility.reserve(64);
	m_dynamicVisibility.reserve(512);
	m_forwardDynamicVisibility.reserve(512);
	m_forwardDynamicVisibilityFrame = 0;
	m_forwardDynamicVisibilityValid = false;
	init_cacades();
}

CRender::~CRender()
{
	// Static destructor: Device/Resources may already be gone, so do not touch them here.
	destroy_resource_policy(false);
	for (FSlideWindowItem it : SWIs)
	{
		xr_free(it.sw);
		it.sw = nullptr;
		it.count = 0;
	}
	SWIs.clear();
}

#include "../../xrEngine/GameFont.h"

void CRender::Statistics(CGameFont* _F)
{
	CGameFont& F = *_F;
	F.OutNext(" **** LT:%2d,LV:%2d **** ", stats.l_total, stats.l_visible);
	stats.l_visible = 0;
	F.OutNext("    S(%2d)   | (%2d)NS   ", stats.l_shadowed, stats.l_unshadowed);
	F.OutNext("smap use[%2d], merge[%2d], finalclip[%2d]", stats.s_used, stats.s_merged - stats.s_used,
	          stats.s_finalclip);
	stats.s_used = 0;
	stats.s_merged = 0;
	stats.s_finalclip = 0;
	F.OutSkip();
	F.OutNext(" **** Occ-Q(%03.1f) **** ", 100.f * f32(stats.o_culled) / f32(stats.o_queries ? stats.o_queries : 1));
	F.OutNext(" total  : %2d", stats.o_queries);
	stats.o_queries = 0;
	F.OutNext(" culled : %2d", stats.o_culled);
	stats.o_culled = 0;
	F.OutSkip();
	u32 ict = stats.ic_total + stats.ic_culled;
	F.OutNext(" **** iCULL(%03.1f) **** ", 100.f * f32(stats.ic_culled) / f32(ict ? ict : 1));
	F.OutNext(" visible: %2d", stats.ic_total);
	stats.ic_total = 0;
	F.OutNext(" culled : %2d", stats.ic_culled);
	stats.ic_culled = 0;
	F.OutSkip();
	F.OutNext("D3D11 resource creation: lane limit=%u, concurrent=%s",
		m_resourceCreationLaneLimit, m_driverConcurrentCreates ? "yes" : "no");
	if (m_vramBudget != 0)
	{
		const float pressure = 100.f * static_cast<float>(
			static_cast<double>(m_vramUsage) / static_cast<double>(m_vramBudget));
		F.OutNext("VRAM: %.0f / %.0f MB (%3.1f%%)%s",
			bytes_to_megabytes(m_vramUsage), bytes_to_megabytes(m_vramBudget), pressure,
			m_vramPressure ? " PRESSURE" : "");
	}
#ifdef DEBUG
	HOM.stats	();
#endif
}

/////////
#pragma comment(lib,"d3dx9.lib")
/*
extern "C"
{
LPCSTR WINAPI	D3DXGetPixelShaderProfile	(LPDIRECT3DDEVICE9  pDevice);
LPCSTR WINAPI	D3DXGetVertexShaderProfile	(LPDIRECT3DDEVICE9	pDevice);
};
*/

void CRender::addShaderOption(const char* name, const char* value)
{
	D3D_SHADER_MACRO macro = {name, value};
	m_ShaderOptions.push_back(macro);
}

template <typename T>
static HRESULT create_shader(
	LPCSTR const pTarget,
	DWORD const* buffer,
	u32 const buffer_size,
	LPCSTR const file_name,
	T*& result,
	bool const disasm
)
{
	result->sh = ShaderTypeTraits<T>::CreateHWShader(buffer, buffer_size);

	ID3DShaderReflection* pReflection = 0;

	HRESULT const _hr = D3DReflect(buffer, buffer_size, IID_PPV_ARGS(&pReflection));
	if (SUCCEEDED(_hr) && pReflection)
	{
		// Parse constant table data
		result->constants.parse(pReflection, ShaderTypeTraits<T>::GetShaderDest());

		_RELEASE(pReflection);
	}
	else
	{
		Msg("! D3DReflectShader %s hr == 0x%08x", file_name, _hr);
	}

	return _hr;
}

static HRESULT create_shader(
	LPCSTR const pTarget,
	DWORD const* buffer,
	u32 const buffer_size,
	LPCSTR const file_name,
	void*& result,
	bool const disasm
)
{
	HRESULT _result = E_FAIL;
	if (pTarget[0] == 'p')
	{
		SPS* sps_result = (SPS*)result;
		_result = HW.pDevice->CreatePixelShader(buffer, buffer_size, 0, &sps_result->ps);
		if (!SUCCEEDED(_result))
		{
			Log("! PS: ", file_name);
			Msg("! CreatePixelShader hr == 0x%08x", _result);
			return E_FAIL;
		}

		ID3DShaderReflection* pReflection = 0;

        _result = D3DReflect(buffer, buffer_size, IID_PPV_ARGS(&pReflection));

		//	Parse constant, texture, sampler binding
		//	Store input signature blob
		if (SUCCEEDED(_result) && pReflection)
		{
			//	Let constant table parse it's data
			sps_result->constants.parse(pReflection, RC_dest_pixel);

			_RELEASE(pReflection);
		}
		else
		{
			Log("! PS: ", file_name);
			Msg("! D3DReflectShader hr == 0x%08x", _result);
		}
	}
	else if (pTarget[0] == 'v')
	{
		SVS* svs_result = (SVS*)result;
		_result = HW.pDevice->CreateVertexShader(buffer, buffer_size, 0, &svs_result->vs);

		if (!SUCCEEDED(_result))
		{
			Log("! VS: ", file_name);
			Msg("! CreatePixelShader hr == 0x%08x", _result);
			return E_FAIL;
		}

		ID3DShaderReflection* pReflection = 0;
        _result = D3DReflect(buffer, buffer_size, IID_PPV_ARGS(&pReflection));

		//	Parse constant, texture, sampler binding
		//	Store input signature blob
		if (SUCCEEDED(_result) && pReflection)
		{
			//	TODO: DX10: share the same input signatures

			//	Store input signature (need only for VS)
			//CHK_DX( D3DxxGetInputSignatureBlob(pShaderBuf->GetBufferPointer(), pShaderBuf->GetBufferSize(), &_vs->signature) );
			ID3DBlob* pSignatureBlob;
			CHK_DX(D3DGetInputSignatureBlob(buffer, buffer_size, &pSignatureBlob));
			VERIFY(pSignatureBlob);

			svs_result->signature = dxRenderDeviceRender::Instance().Resources->_CreateInputSignature(pSignatureBlob);

			_RELEASE(pSignatureBlob);

			//	Let constant table parse it's data
			svs_result->constants.parse(pReflection, RC_dest_vertex);

			_RELEASE(pReflection);
		}
		else
		{
			Log("! VS: ", file_name);
			Msg("! D3DXFindShaderComment hr == 0x%08x", _result);
		}
	}
	else if (pTarget[0] == 'g')
	{
		SGS* sgs_result = (SGS*)result;
		_result = HW.pDevice->CreateGeometryShader(buffer, buffer_size, 0, &sgs_result->gs);
		if (!SUCCEEDED(_result))
		{
			Log("! GS: ", file_name);
			Msg("! CreateGeometryShaderhr == 0x%08x", _result);
			return E_FAIL;
		}

		ID3DShaderReflection* pReflection = 0;

        _result = D3DReflect(buffer, buffer_size, IID_PPV_ARGS(&pReflection));

		//	Parse constant, texture, sampler binding
		//	Store input signature blob
		if (SUCCEEDED(_result) && pReflection)
		{
			//	Let constant table parse it's data
			sgs_result->constants.parse(pReflection, RC_dest_geometry);

			_RELEASE(pReflection);
		}
		else
		{
			Log("! PS: ", file_name);
			Msg("! D3DReflectShader hr == 0x%08x", _result);
		}
	}
	else if (pTarget[0] == 'c')
	{
		_result = create_shader(pTarget, buffer, buffer_size, file_name, (SCS*&)result, disasm);
	}
	else if (pTarget[0] == 'h')
	{
		_result = create_shader(pTarget, buffer, buffer_size, file_name, (SHS*&)result, disasm);
	}
	else if (pTarget[0] == 'd')
	{
		_result = create_shader(pTarget, buffer, buffer_size, file_name, (SDS*&)result, disasm);
	}
	else
	{
		NODEFAULT;
	}

	if (disasm)
	{
		ID3DBlob* disasm = 0;
		D3DDisassemble(buffer, buffer_size, FALSE, 0, &disasm);
		//D3DXDisassembleShader		(LPDWORD(code->GetBufferPointer()), FALSE, 0, &disasm );
		string_path dname;
		strconcat(sizeof(dname), dname, "disasm\\", file_name,
		          ('v' == pTarget[0]) ? ".vs" : ('p' == pTarget[0]) ? ".ps" : ".gs");
		IWriter* W = FS.w_open("$logs$", dname);
		W->w(disasm->GetBufferPointer(), (u32)disasm->GetBufferSize());
		FS.w_close(W);
		_RELEASE(disasm);
	}

	return _result;
}

//--------------------------------------------------------------------------------------------------------------
class includer : public ID3DInclude
{
public:
	HRESULT __stdcall Open(D3D_INCLUDE_TYPE IncludeType, LPCSTR pFileName, LPCVOID pParentData, LPCVOID* ppData,
	                       UINT* pBytes)
	{
		string_path pname;
		strconcat(sizeof(pname), pname, ::Render->getShaderPath(), pFileName);
		IReader* R = FS.r_open("$game_shaders$", pname);
		if (0 == R)
		{
			// possibly in shared directory or somewhere else - open directly
			R = FS.r_open("$game_shaders$", pFileName);
			if (0 == R) return E_FAIL;
		}

		// duplicate and zero-terminate
		u32 size = R->length();
		u8* data = xr_alloc<u8>(size + 1);
		CopyMemory(data, R->pointer(), size);
		data[size] = 0;
		FS.r_close(R);

		*ppData = data;
		*pBytes = size;
		return D3D_OK;
	}

	HRESULT __stdcall Close(LPCVOID pData)
	{
		xr_free(pData);
		return D3D_OK;
	}
};

// A depth-only pass of an alpha-tested material (grass in the shadow maps) needs its pixel shader only for the discard.
// The material's own source is preprocessed, its main renamed and called from an empty main with the same inputs: the
// compiler drops everything that does not decide the discard, so the depth is bit for bit the material's, for any mod.
// Empty when the source does not have exactly one main definition: the caller compiles the original.
static xr_string wrap_depth_only_ps(DWORD const* src, UINT len, D3D_SHADER_MACRO const* defines, ID3DInclude* include,
	bool const_tables)
{
	ID3DBlob* text = nullptr;
	ID3DBlob* errors = nullptr;
	const HRESULT hr = D3DPreprocess(src, len, "", defines, include, &text, &errors);
	_RELEASE(errors);
	if (FAILED(hr) || !text)
	{
		_RELEASE(text);
		return {};
	}
	xr_string s(static_cast<const char*>(text->GetBufferPointer()), text->GetBufferSize());
	text->Release();
	while (!s.empty() && !s.back())
		s.pop_back();
	auto ident = [](char c) { return isalnum(u8(c)) || c == '_'; };
	size_t at = xr_string::npos, open = 0, close = 0;
	for (size_t p = s.find("main"); p != xr_string::npos; p = s.find("main", p + 4))
	{
		if ((p && ident(s[p - 1])) || (p + 4 < s.size() && ident(s[p + 4])))
			continue;
		size_t q = p + 4;
		while (q < s.size() && isspace(u8(s[q])))
			++q;
		if (q >= s.size() || s[q] != '(')
			continue;
		size_t r = q;
		for (int depth = 0; r < s.size(); ++r)
			if (s[r] == '(')
				++depth;
			else if (s[r] == ')' && !--depth)
				break;
		size_t b = r + 1;
		while (b < s.size() && s[b] != '{' && s[b] != ';')
			++b;
		if (b >= s.size() || s[b] != '{')
			continue; // a declaration
		if (at != xr_string::npos)
			return {};
		at = p, open = q, close = r;
	}
	if (at == xr_string::npos)
		return {};

	// Inputs stay parameters of the new main as they are written (same signature); outputs become locals
	xr_string inputs, locals, args;
	const xr_string params = s.substr(open + 1, close - open - 1);
	size_t from = 0;
	for (int depth = 0, i = 0; i <= int(params.size()); ++i)
	{
		const char c = i < int(params.size()) ? params[i] : ',';
		if (c == '(' || c == '[')
			++depth;
		else if (c == ')' || c == ']')
			--depth;
		if (c != ',' || depth)
			continue;
		xr_string param = params.substr(from, i - from);
		from = i + 1;
		const size_t colon = param.find(':');
		xr_string decl = colon == xr_string::npos ? param : param.substr(0, colon);
		while (!decl.empty() && isspace(u8(decl.back())))
			decl.pop_back();
		decl.erase(0, decl.find_first_not_of(" \t\r\n"));
		if (decl.empty() || decl == "void")
			continue;
		size_t end = decl.size();
		if (decl.back() == ']')
			end = decl.find('[');
		while (end && isspace(u8(decl[end - 1])))
			--end;
		size_t begin = end;
		while (begin && ident(decl[begin - 1]))
			--begin;
		const xr_string name = decl.substr(begin, end - begin);
		if (name.empty())
			return {};
		bool output = false;
		xr_string type;
		for (size_t w = 0; w < begin;)
		{
			while (w < begin && !ident(decl[w]))
				++w;
			size_t e = w;
			while (e < begin && ident(decl[e]))
				++e;
			const xr_string word = decl.substr(w, e - w);
			if (word == "out" || word == "inout")
				output = true;
			else if (!word.empty() && word != "in" && word != "uniform")
				type += word + " ";
			w = e;
		}
		if (output)
			locals += "\t" + type + name + decl.substr(end) + ";\n";
		else
			inputs += (inputs.empty() ? "" : ", ") + param;
		args += (args.empty() ? "" : ", ") + name;
	}
	s.replace(at, 4, "quark_depth_main");
	s += "\nvoid main(" + inputs + ")\n{\n" + locals + "\tquark_depth_main(" + args + ");\n}\n";
	// "static T name[N] = {...}" tables are filled again by every invocation unless they are const
	for (size_t p = s.find("static"); const_tables && p != xr_string::npos; p = s.find("static", p + 6))
	{
		if ((p && ident(s[p - 1])) || (p + 6 < s.size() && ident(s[p + 6])))
			continue;
		const size_t semicolon = s.find(';', p);
		const size_t bracket = s.find('[', p), brace = s.find('{', p), equal = s.find('=', p);
		size_t w = p + 6;
		while (w < s.size() && isspace(u8(s[w])))
			++w;
		if (!s.compare(w, 5, "const") || semicolon == xr_string::npos || bracket > semicolon || equal > semicolon ||
			brace > semicolon || s.find('(', p) < equal)
			continue;
		s.insert(p + 6, " const");
	}
	return s;
}

// The input signatures of two pixel shaders are the same (the depth-only one links to the material's vertex shaders)
static bool same_input_signature(ID3DBlob* a, ID3DBlob* b)
{
	ID3DShaderReflection* ra = nullptr;
	ID3DShaderReflection* rb = nullptr;
	bool same = SUCCEEDED(D3DReflect(a->GetBufferPointer(), a->GetBufferSize(), IID_PPV_ARGS(&ra))) &&
		SUCCEEDED(D3DReflect(b->GetBufferPointer(), b->GetBufferSize(), IID_PPV_ARGS(&rb)));
	D3D11_SHADER_DESC da = {}, db = {};
	same = same && SUCCEEDED(ra->GetDesc(&da)) && SUCCEEDED(rb->GetDesc(&db)) && da.InputParameters == db.InputParameters;
	for (UINT i = 0; same && i < da.InputParameters; ++i)
	{
		D3D11_SIGNATURE_PARAMETER_DESC pa, pb;
		same = SUCCEEDED(ra->GetInputParameterDesc(i, &pa)) && SUCCEEDED(rb->GetInputParameterDesc(i, &pb)) &&
			!xr_strcmp(pa.SemanticName, pb.SemanticName) && pa.SemanticIndex == pb.SemanticIndex &&
			pa.Register == pb.Register && pa.SystemValueType == pb.SystemValueType &&
			pa.ComponentType == pb.ComponentType && pa.Mask == pb.Mask;
	}
	_RELEASE(ra);
	_RELEASE(rb);
	return same;
}

static inline bool match_shader_id(LPCSTR const debug_shader_id, LPCSTR const full_shader_id,
                                   FS_FileSet const& file_set, string_path& result);

HRESULT CRender::shader_compile(
	LPCSTR name,
	DWORD const* pSrcData,
	UINT SrcDataLen,
	LPCSTR pFunctionName,
	LPCSTR pTarget,
	DWORD Flags,
	void*& result)
{
	PROF_EVENT();
	PROF_TEXT(name);

	D3D_SHADER_MACRO defines [128];
	int def_it = 0;
	char c_smapsize [32];
	char c_sun_shafts [32];
	char c_ssao [32];
	char c_sun_quality [32];
	char c_smaa_quality [32];

	// SSS preprocessor stuff
	char c_ssfx_sss_dir_quality[32];
	char c_ssfx_sss_omni_quality[32];
	char c_ssfx_terrain_pom_refine[32];
	char c_ssfx_pom_refine[32];
	char c_ssfx_il[32];
	char c_ssfx_ao[32];
	char c_ssfx_water[32];
	char c_ssfx_water_parallax[32];
	char c_ssr_quality[32];
	char c_rain_quality[32];
	char c_inter_grass[32];

	char sh_name[MAX_PATH] = "";

	for (u32 i = 0; i < m_ShaderOptions.size(); ++i)
	{
		defines[def_it++] = m_ShaderOptions[i];
	}

	u32 len = xr_strlen(sh_name);
	// Atmospherics selects the named float4 input in hashed_alpha.h at 7.
	defines[def_it++] = {"SHADER_BUS", "7"};
	sh_name[len++] = '7';
	// options
	{
		xr_sprintf(c_smapsize, "%04d", u32(o.smapsize));
		defines[def_it].Name = "SMAP_size";
		defines[def_it].Definition = c_smapsize;
		def_it ++;
		VERIFY(xr_strlen(c_smapsize) == 4);
		xr_strcat(sh_name, c_smapsize);
		len += 4;
	}

	if (o.fp16_filter)
	{
		defines[def_it].Name = "FP16_FILTER";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(o.fp16_filter);
	++len;

	if (o.fp16_blend)
	{
		defines[def_it].Name = "FP16_BLEND";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(o.fp16_blend);
	++len;

	if (o.HW_smap)
	{
		defines[def_it].Name = "USE_HWSMAP";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(o.HW_smap);
	++len;

	if (o.HW_smap_PCF)
	{
		defines[def_it].Name = "USE_HWSMAP_PCF";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(o.HW_smap_PCF);
	++len;

	if (o.HW_smap_FETCH4)
	{
		defines[def_it].Name = "USE_FETCH4";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(o.HW_smap_FETCH4);
	++len;

	if (o.sjitter)
	{
		defines[def_it].Name = "USE_SJITTER";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(o.sjitter);
	++len;

	if (HW.Caps.raster_major >= 3)
	{
		defines[def_it].Name = "USE_BRANCHING";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(HW.Caps.raster_major >= 3);
	++len;

	if (HW.Caps.geometry.bVTF)
	{
		defines[def_it].Name = "USE_VTF";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(HW.Caps.geometry.bVTF);
	++len;

	if (o.Tshadows)
	{
		defines[def_it].Name = "USE_TSHADOWS";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(o.Tshadows);
	++len;

	if (ps_r2_anomaly_flags.test(R2_AN_FLAG_MBLUR))
	{
		defines[def_it].Name = "USE_MBLUR";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(ps_r2_anomaly_flags.test(R2_AN_FLAG_MBLUR));
	++len;

	if (o.sunfilter)
	{
		defines[def_it].Name = "USE_SUNFILTER";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(o.sunfilter);
	++len;

	if (o.sunstatic)
	{
		defines[def_it].Name = "USE_R2_STATIC_SUN";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(o.sunstatic);
	++len;

	if (o.forceskinw)
	{
		defines[def_it].Name = "SKIN_COLOR";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(o.forceskinw);
	++len;

	if (o.ssao_blur_on)
	{
		defines[def_it].Name = "USE_SSAO_BLUR";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(o.ssao_blur_on);
	++len;

	if (o.ssao_hdao)
	{
		defines[def_it].Name = "HDAO";
		defines[def_it].Definition = "1";
		def_it ++;
		sh_name[len] = '1';
		++len;
		sh_name[len] = '0';
		++len;
		sh_name[len] = '0';
		++len;
	}
	else
	{
		sh_name[len] = '0';
		++len;
		sh_name[len] = '0' + char(o.ssao_hbao);
		++len;
		sh_name[len] = '0' + char(o.ssao_half_data);
		++len;
		if (o.ssao_hbao)
		{
			defines[def_it].Name = "SSAO_OPT_DATA";
			if (o.ssao_half_data)
			{
				defines[def_it].Definition = "2";
			}
			else
			{
				defines[def_it].Definition = "1";
			}
			def_it ++;

			if (o.hbao_vectorized)
			{
				defines[def_it].Name = "VECTORIZED_CODE";
				defines[def_it].Definition = "1";
				def_it ++;
			}

			defines[def_it].Name = "USE_HBAO";
			defines[def_it].Definition = "1";
			def_it ++;
		}
	}

	if (o.dx10_msaa)
	{
		static char def[ 256 ];
		//if( m_MSAASample < 0 )
		//{
		def[0] = '0';
		//	sh_name[len]='0'; ++len;
		//}
		//else
		//{
		//	def[0]= '0' + char(m_MSAASample);
		//	sh_name[len]='0' + char(m_MSAASample); ++len;
		//}
		def[1] = 0;
		defines[def_it].Name = "ISAMPLE";
		defines[def_it].Definition = def;
		def_it ++;
		sh_name[len] = '0';
		++len;
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	// skinning
	if (m_skinning < 0)
	{
		defines[def_it].Name = "SKIN_NONE";
		defines[def_it].Definition = "1";
		def_it ++;
		sh_name[len] = '1';
		++len;
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	if (0 == m_skinning)
	{
		defines[def_it].Name = "SKIN_0";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(0 == m_skinning);
	++len;

	if (1 == m_skinning)
	{
		defines[def_it].Name = "SKIN_1";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(1 == m_skinning);
	++len;

	if (2 == m_skinning)
	{
		defines[def_it].Name = "SKIN_2";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(2 == m_skinning);
	++len;

	if (3 == m_skinning)
	{
		defines[def_it].Name = "SKIN_3";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(3 == m_skinning);
	++len;

	if (4 == m_skinning)
	{
		defines[def_it].Name = "SKIN_4";
		defines[def_it].Definition = "1";
		def_it ++;
	}
	sh_name[len] = '0' + char(4 == m_skinning);
	++len;

	//	Igor: need restart options
	if (RImplementation.o.advancedpp && ps_r2_ls_flags.test(R2FLAG_SOFT_WATER))
	{
		defines[def_it].Name = "USE_SOFT_WATER";
		defines[def_it].Definition = "1";
		def_it ++;
		sh_name[len] = '1';
		++len;
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	if (RImplementation.o.advancedpp && ps_r2_ls_flags.test(R2FLAG_SOFT_PARTICLES))
	{
		defines[def_it].Name = "USE_SOFT_PARTICLES";
		defines[def_it].Definition = "1";
		def_it ++;
		sh_name[len] = '1';
		++len;
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	if (RImplementation.o.advancedpp && ps_r2_ls_flags.test(R2FLAG_DOF))
	{
		defines[def_it].Name = "USE_DOF";
		defines[def_it].Definition = "1";
		def_it ++;
		sh_name[len] = '1';
		++len;
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	if (RImplementation.o.advancedpp && ps_sunshafts_mode)
	{
		xr_sprintf(c_sun_shafts, "%d", ps_r_sun_shafts);
		defines[def_it].Name = "SUN_SHAFTS_QUALITY";
		defines[def_it].Definition = c_sun_shafts;
		def_it ++;
		sh_name[len] = '0' + char(ps_r_sun_shafts);
		++len;
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	if (RImplementation.o.advancedpp && ps_r_ssao)
	{
		xr_sprintf(c_ssao, "%d", ps_r_ssao);
		defines[def_it].Name = "SSAO_QUALITY";
		defines[def_it].Definition = c_ssao;
		def_it ++;
		sh_name[len] = '0' + char(ps_r_ssao);
		++len;
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	if (RImplementation.o.advancedpp && ps_r_sun_quality)
	{
		xr_sprintf(c_sun_quality, "%d", ps_r_sun_quality);
		defines[def_it].Name = "SUN_QUALITY";
		defines[def_it].Definition = c_sun_quality;
		def_it ++;
		sh_name[len] = '0' + char(ps_r_sun_quality);
		++len;
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	if (RImplementation.o.advancedpp && ps_r2_ls_flags.test(R2FLAG_STEEP_PARALLAX))
	{
		defines[def_it].Name = "ALLOW_STEEPPARALLAX";
		defines[def_it].Definition = "1";
		def_it ++;
		sh_name[len] = '1';
		++len;
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	//////////////////////////////////lvutner	

	if (ps_r2_anomaly_flags.test(R2_AN_FLAG_WATER_REFLECTIONS))
	{
		defines[def_it].Name = "USE_REFLECTIONS";
		defines[def_it].Definition = "1";
		def_it ++;
		sh_name[len] = '1';
		++len;
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	if (ps_smaa_quality)
	{
		xr_sprintf(c_smaa_quality, "%d", ps_smaa_quality);
		defines[def_it].Name = "SMAA_QUALITY";
		defines[def_it].Definition = c_smaa_quality;
		def_it++;
		sh_name[len] = '0' + char(ps_smaa_quality);
		++len;
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	//Useful shit. 
	if (HW.Caps.id_vendor == 0x1002) //AMD hardware
	{
		defines[def_it].Name = "INT_RENDER_AMD";
		defines[def_it].Definition = "1";
		def_it++;
	}

	if (HW.Caps.id_vendor == 0x10DE) //NVidia hardware
	{
		defines[def_it].Name = "INT_RENDER_NVIDIA";
		defines[def_it].Definition = "1";
		def_it++;
	}

	/////////////////////////////////////////////

	//R_ASSERT						( !o.dx10_sm4_1 );
	if (o.dx10_sm4_1)
	{
		defines[def_it].Name = "SM_4_1";
		defines[def_it].Definition = "1";
		def_it++;
	}
	sh_name[len] = '0' + char(o.dx10_sm4_1);
	++len;

	R_ASSERT(HW.FeatureLevel>=D3D_FEATURE_LEVEL_11_0);
	if (HW.FeatureLevel >= D3D_FEATURE_LEVEL_11_0)
	{
		defines[def_it].Name = "SM_5";
		defines[def_it].Definition = "1";
		def_it++;
	}
	sh_name[len] = '0' + char(HW.FeatureLevel >= D3D_FEATURE_LEVEL_11_0);
	++len;

	if (o.dx10_minmax_sm)
	{
		defines[def_it].Name = "USE_MINMAX_SM";
		defines[def_it].Definition = "1";
		def_it++;
	}
	sh_name[len] = '0' + char(o.dx10_minmax_sm != 0);
	++len;

	if (ps_ssfx_rain_1.w > 0)
	{
		xr_sprintf(c_rain_quality, "%d", u8(ps_ssfx_rain_1.w));
		defines[def_it].Name = "SSFX_RAIN_QUALITY";
		defines[def_it].Definition = c_rain_quality;
		def_it++;
		xr_strcat(sh_name, c_rain_quality);
		len += xr_strlen(c_rain_quality);
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	if (ps_ssfx_grass_interactive.y > 0)
	{
		xr_sprintf(c_inter_grass, "%d", u8(ps_ssfx_grass_interactive.y));
		defines[def_it].Name = "SSFX_INT_GRASS";
		defines[def_it].Definition = c_inter_grass;
		def_it++;
		xr_strcat(sh_name, c_inter_grass);
		len += xr_strlen(c_inter_grass);
	}
	else
	{
		sh_name[len] = '0';
		++len;
	}

	xr_sprintf(c_ssr_quality, "%d", u8(std::min(std::max(ps_ssfx_ssr_quality, 0), 5)));
	defines[def_it].Name = "SSFX_SSR_QUALITY";
	defines[def_it].Definition = c_ssr_quality;
	def_it++;
	xr_strcat(sh_name, c_ssr_quality);
	len += xr_strlen(c_ssr_quality);

	xr_sprintf(c_ssfx_water, "%d", u8(std::min(std::max(ps_ssfx_water_quality.x, 0.0f), 4.0f)));
	defines[def_it].Name = "SSFX_WATER_QUALITY";
	defines[def_it].Definition = c_ssfx_water;
	def_it++;
	xr_strcat(sh_name, c_ssfx_water);
	len += xr_strlen(c_ssfx_water);

	xr_sprintf(c_ssfx_water_parallax, "%d", u8(std::min(std::max(ps_ssfx_water_quality.y, 0.0f), 3.0f)));
	defines[def_it].Name = "SSFX_WATER_PARALLAX";
	defines[def_it].Definition = c_ssfx_water_parallax;
	def_it++;
	xr_strcat(sh_name, c_ssfx_water_parallax);
	len += xr_strlen(c_ssfx_water_parallax);

	xr_sprintf(c_ssfx_il, "%d", u8(std::min(std::max(ps_ssfx_il_quality, 0), 64)));
	defines[def_it].Name = "SSFX_IL_QUALITY";
	defines[def_it].Definition = c_ssfx_il;
	def_it++;
	xr_strcat(sh_name, c_ssfx_il);
	len += xr_strlen(c_ssfx_il);

	xr_sprintf(c_ssfx_ao, "%d", u8(std::min(std::max(ps_ssfx_ao_quality, 2), 8)));
	defines[def_it].Name = "SSFX_AO_QUALITY";
	defines[def_it].Definition = c_ssfx_ao;
	def_it++;
	xr_strcat(sh_name, c_ssfx_ao);
	len += xr_strlen(c_ssfx_ao);

	xr_sprintf(c_ssfx_pom_refine, "%d", u8(std::min(std::max(ps_ssfx_pom_refine, 0), 1)));
	defines[def_it].Name = "SSFX_POM_REFINE";
	defines[def_it].Definition = c_ssfx_pom_refine;
	def_it++;
	xr_strcat(sh_name, c_ssfx_pom_refine);
	len += xr_strlen(c_ssfx_pom_refine);

	xr_sprintf(c_ssfx_terrain_pom_refine, "%d", u8(std::min(std::max(ps_ssfx_terrain_pom_refine, 0), 1)));
	defines[def_it].Name = "SSFX_TERRA_POM_REFINE";
	defines[def_it].Definition = c_ssfx_terrain_pom_refine;
	def_it++;
	xr_strcat(sh_name, c_ssfx_terrain_pom_refine);
	len += xr_strlen(c_ssfx_terrain_pom_refine);

	xr_sprintf(c_ssfx_sss_dir_quality, "%d", u8(std::min(std::max((int)ps_ssfx_sss_quality.x, 1), 24)));
	defines[def_it].Name = "SSFX_SSS_DIR_QUALITY";
	defines[def_it].Definition = c_ssfx_sss_dir_quality;
	def_it++;
	xr_strcat(sh_name, c_ssfx_sss_dir_quality);
	len += xr_strlen(c_ssfx_sss_dir_quality);

	xr_sprintf(c_ssfx_sss_omni_quality, "%d", u8(std::min(std::max((int)ps_ssfx_sss_quality.y, 1), 12)));
	defines[def_it].Name = "SSFX_SSS_OMNI_QUALITY";
	defines[def_it].Definition = c_ssfx_sss_omni_quality;
	def_it++;
	xr_strcat(sh_name, c_ssfx_sss_omni_quality);
	len += xr_strlen(c_ssfx_sss_omni_quality);

	defines[def_it].Name = "SSFX_MODEXE";
	defines[def_it].Definition = "1";
	def_it++;
	sh_name[len] = '1';
	++len;

	//Be carefull!!!!! this should be at the end to correctly generate
	//compiled shader name;
	// add a #define for DX10_1 MSAA support
	if (o.dx10_msaa)
	{
		defines[def_it].Name = "USE_MSAA";
		defines[def_it].Definition = "1";
		def_it ++;
		sh_name[len] = '1';
		++len;

		static char samples[2];

		defines[def_it].Name = "MSAA_SAMPLES";
		samples[0] = char(o.dx10_msaa_samples) + '0';
		samples[1] = 0;
		defines[def_it].Definition = samples;
		def_it ++;
		sh_name[len] = '0' + char(o.dx10_msaa_samples);
		++len;

		if (o.dx10_msaa_opt)
		{
			defines[def_it].Name = "MSAA_OPTIMIZATION";
			defines[def_it].Definition = "1";
			def_it ++;
		}
		sh_name[len] = '0' + char(o.dx10_msaa_opt);
		++len;

		switch (o.dx10_msaa_alphatest)
		{
		case MSAA_ATEST_DX10_0_ATOC:
			defines[def_it].Name = "MSAA_ALPHATEST_DX10_0_ATOC";
			defines[def_it].Definition = "1";
			def_it ++;
			sh_name[len] = '1';
			++len;
			sh_name[len] = '0';
			++len;
			sh_name[len] = '0';
			++len;
			break;
		case MSAA_ATEST_DX10_1_ATOC:
			defines[def_it].Name = "MSAA_ALPHATEST_DX10_1_ATOC";
			defines[def_it].Definition = "1";
			def_it ++;
			sh_name[len] = '0';
			++len;
			sh_name[len] = '1';
			++len;
			sh_name[len] = '0';
			++len;
			break;
		case MSAA_ATEST_DX10_1_NATIVE:
			defines[def_it].Name = "MSAA_ALPHATEST_DX10_1";
			defines[def_it].Definition = "1";
			def_it ++;
			sh_name[len] = '0';
			++len;
			sh_name[len] = '0';
			++len;
			sh_name[len] = '1';
			++len;
			break;
		default:
			sh_name[len] = '0';
			++len;
			sh_name[len] = '0';
			++len;
			sh_name[len] = '0';
			++len;
		}
	}
	else
	{
		sh_name[len] = '0';
		++len;
		sh_name[len] = '0';
		++len;
		sh_name[len] = '0';
		++len;
		sh_name[len] = '0';
		++len;
		sh_name[len] = '0';
		++len;
		sh_name[len] = '0';
		++len;
	}

	sh_name[len] = 0;

	// finish
	defines[def_it].Name = 0;
	defines[def_it].Definition = 0;
	def_it ++;

	// 
	if (0 == xr_strcmp(pFunctionName, "main"))
	{
		switch (pTarget[0])
		{
		case 'v': pTarget = "vs_5_0"; break;
		case 'p': pTarget = "ps_5_0"; break;
		case 'g': pTarget = "gs_5_0"; break;
		case 'c': pTarget = "cs_5_0"; break;
		default: break;
		}
	}

	HRESULT _result = E_FAIL;

	string_path folder_name, folder;
	xr_strcpy(folder, "r3\\objects\\r4\\");
	xr_strcat(folder, name);
	xr_strcat(folder, ".");

	char extension[3];
	strncpy_s(extension, pTarget, 2);
	xr_strcat(folder, extension);

	FS.update_path(folder_name, "$game_shaders$", folder);
	xr_strcat(folder_name, "\\");

	m_file_set.clear();
	FS.file_list(m_file_set, folder_name, FS_ListFiles | FS_RootOnly, "*");

	string_path temp_file_name, file_name;
	bool const useGeneratedShaderCache =
		psDeviceFlags2.test(rsPrecompiledShaders) || !match_shader_id(name, sh_name, m_file_set, temp_file_name);
	if (useGeneratedShaderCache)
	{
		string_path file;
		xr_strcpy(file, "shaders_cache\\r4\\");
		xr_strcat(file, name);
		xr_strcat(file, ".");
		xr_strcat(file, extension);
		xr_strcat(file, "\\");
		xr_strcat(file, sh_name);
		FS.update_path(file_name, "$app_data_root$", file);
	}
	else
	{
		xr_strcpy(file_name, folder_name);
		xr_strcat(file_name, temp_file_name);
	}

	u32 source_crc = 0;
	if (useGeneratedShaderCache)
		source_crc = getShaderSourceCrc32(pSrcData, SrcDataLen, ::Render->getShaderPath());

	if (FS.exist(file_name))
	{
		IReader* file = FS.r_open(file_name);
		if (useGeneratedShaderCache)
		{
			if (file->length() > 8)
			{
				u32 const saved_source_crc = file->r_u32();
				if (saved_source_crc == source_crc)
				{
					u32 const crc = file->r_u32();
					u32 const real_crc = crc32(file->pointer(), file->elapsed());

					if (real_crc == crc)
					{
						_result = create_shader(pTarget, (DWORD*)file->pointer(), file->elapsed(), file_name, result, o.disasm);
					}
				}
				else
				{
					Msg("~Shader cache source CRC mismatch for '%s': cached=0x%08x current=0x%08x, recompiling",
						name, saved_source_crc, source_crc);
				}
			}
		}
		else if (file->length() > 4)
		{
			u32 const crc = file->r_u32();

			u32 const real_crc = crc32(file->pointer(), file->elapsed());

			if (real_crc == crc)
			{
				_result = create_shader(pTarget, (DWORD*)file->pointer(), file->elapsed(), file_name, result, o.disasm);
			}
		}
		file->close();
	}

	if (FAILED(_result))
	{
		includer Includer;
		LPD3DBLOB pShaderBuf = NULL;
		LPD3DBLOB pErrorBuf = NULL;
		_result =
			D3DCompile(
				pSrcData,
				SrcDataLen,
				"", //NULL, //LPCSTR pFileName,	//	NVPerfHUD bug workaround.
				defines, &Includer, pFunctionName,
				pTarget,
				Flags, 0,
				&pShaderBuf,
				&pErrorBuf
			);
		// The depth-only variant (CResourceManager::_CreatePS "@depth"); the material's own shader if it cannot be wrapped
		// or its inputs would change
		if (SUCCEEDED(_result) && strstr(name, "@depth"))
		{
			xr_string wrapped = wrap_depth_only_ps(pSrcData, SrcDataLen, defines, &Includer, true);
			LPD3DBLOB pDepthBuf = NULL;
			LPD3DBLOB pDepthErrors = NULL;
			if (!wrapped.empty() && FAILED(D3DCompile(wrapped.c_str(), wrapped.size(), "", NULL, NULL, pFunctionName, pTarget,
				Flags, 0, &pDepthBuf, &pDepthErrors)))
			{
				_RELEASE(pDepthErrors);
				wrapped = wrap_depth_only_ps(pSrcData, SrcDataLen, defines, &Includer, false);
			}
			if (!wrapped.empty() && (pDepthBuf || SUCCEEDED(D3DCompile(wrapped.c_str(), wrapped.size(), "", NULL, NULL,
				pFunctionName, pTarget, Flags, 0, &pDepthBuf, &pDepthErrors))) && same_input_signature(pShaderBuf, pDepthBuf))
			{
				pShaderBuf->Release();
				pShaderBuf = pDepthBuf;
				pDepthBuf = NULL;
			}
			else
				Msg("! depth-only pixel shader %s: %s, the material's own is used", name,
					wrapped.empty() ? "no single main" : pDepthErrors ? (LPCSTR)pDepthErrors->GetBufferPointer() : "inputs differ");
			_RELEASE(pDepthBuf);
			_RELEASE(pDepthErrors);
		}

		if (SUCCEEDED(_result))
		{
			IWriter* file = FS.w_open(file_name);

			u32 const crc = crc32(pShaderBuf->GetBufferPointer(), pShaderBuf->GetBufferSize());

			if (useGeneratedShaderCache)
				file->w_u32(source_crc);

			file->w_u32(crc);
			file->w(pShaderBuf->GetBufferPointer(), (u32)pShaderBuf->GetBufferSize());
			FS.w_close(file);

			_result = create_shader(pTarget, (DWORD*)pShaderBuf->GetBufferPointer(), (u32)pShaderBuf->GetBufferSize(),
			                        file_name, result, o.disasm);
		}
		else
		{
			//			Msg						( "! shader compilation failed" );
			Log("! ", file_name);
			if (pErrorBuf)
				Log("! error: ", (LPCSTR)pErrorBuf->GetBufferPointer());
			else
				Msg("Can't compile shader hr=0x%08x", _result);
		}
	}

	return _result;
}

static inline bool match_shader(LPCSTR const debug_shader_id, LPCSTR const full_shader_id, LPCSTR const mask,
                                size_t const mask_length)
{
	u32 const full_shader_id_length = xr_strlen(full_shader_id);
	R_ASSERT2(
		full_shader_id_length == mask_length,
		make_string(
			"bad cache for shader %s, [%s], [%s]",
			debug_shader_id,
			mask,
			full_shader_id
		)
	);
	char const* i = full_shader_id;
	char const* const e = full_shader_id + full_shader_id_length;
	char const* j = mask;
	for (; i != e; ++i, ++j)
	{
		if (*i == *j)
			continue;

		if (*j == '_')
			continue;

		return false;
	}

	return true;
}

static inline bool match_shader_id(LPCSTR const debug_shader_id, LPCSTR const full_shader_id,
                                   FS_FileSet const& file_set, string_path& result)
{
#if 0
	strcpy_s					( result, "" );
	return						false;
#else // #if 1
#ifdef DEBUG
	LPCSTR temp					= "";
	bool found					= false;
	FS_FileSet::const_iterator	i = file_set.begin();
	FS_FileSet::const_iterator	const e = file_set.end();
	for ( ; i != e; ++i ) {
		if ( match_shader(debug_shader_id, full_shader_id, (*i).name.c_str(), (*i).name.size() ) ) {
			VERIFY				( !found );
			found				= true;
			temp				= (*i).name.c_str();
		}
	}

	xr_strcpy					( result, temp );
	return						found;
#else // #ifdef DEBUG
	FS_FileSet::const_iterator i = file_set.begin();
	FS_FileSet::const_iterator const e = file_set.end();
	for (; i != e; ++i)
	{
		if (match_shader(debug_shader_id, full_shader_id, (*i).name.c_str(), (*i).name.size()))
		{
			xr_strcpy(result, (*i).name.c_str());
			return true;
		}
	}

	return false;
#endif // #ifdef DEBUG
#endif// #if 1
}
