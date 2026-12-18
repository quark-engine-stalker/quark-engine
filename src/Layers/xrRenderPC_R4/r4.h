#pragma once

#include "../xrRender/r__dsgraph_structure.h"
#include "../xrRender/r__occlusion.h"

#include "../xrRender/PSLibrary.h"

#include "r2_types.h"
#include "r4_rendertarget.h"

#include "../xrRender/hom.h"
#include "../xrRender/detailmanager.h"
#include "../xrRender/modelpool.h"
#include "../xrRender/wallmarksengine.h"

#include "smap_allocator.h"
#include "../xrRender/light_db.h"
#include "light_render_direct.h"
#include "../xrRender/LightTrack.h"
#include "../xrRender/r_sun_cascades.h"

#include "../../xrEngine/irenderable.h"
#include "../../xrEngine/fmesh.h"
#include "../../xrCore/mt_tasks.h"

class dxRender_Visual;
struct IDXGIAdapter3;

// definition
class CRender : public R_dsgraph_structure
{
public:
	enum
	{
		PHASE_NORMAL = 0,
		// E[0]
		PHASE_SMAP = 1,
		// E[1]
	};

	enum
	{
		MSAA_ATEST_NONE = 0x0,
		//	Hi bit - DX10.1 mode
		MSAA_ATEST_DX10_0_ATOC = 0x1,
		//	Lo bit - ATOC mode
		MSAA_ATEST_DX10_1_NATIVE = 0x2,
		MSAA_ATEST_DX10_1_ATOC = 0x3,
	};

	enum
	{
		MMSM_OFF = 0,
		MMSM_ON,
		MMSM_AUTO,
		MMSM_AUTODETECT
	};

public:
	struct _options
	{
		u32 ssfx_branches : 1;
		u32 ssfx_blood : 1;
		u32 ssfx_rain : 1;
		u32 ssfx_hud_raindrops : 1;
		u32 ssfx_ssr : 1;
		u32 ssfx_terrain : 1;
		u32 ssfx_volumetric : 1;
		u32 ssfx_water : 1;
		u32 ssfx_wave_build : 1;
		u32 ssfx_ripples : 1;
		u32 ssfx_special_pos : 1;
		u32 ssfx_terrain_build : 1;
		u32 ssfx_ao : 1;
		u32 ssfx_il : 1;
		u32 ssfx_core : 1;
		u32 ssfx_pos_upscale : 1;
		u32 ssfx_bloom : 1;
		u32 ssfx_sss : 1;
		u32 ssfx_fog : 1;
		u32 ssfx_motionblur : 1;
		u32 ssfx_taa : 1;
		u32 ssfx_motionvectors : 1;
		u32 ssfx_glass : 1;

		u32 bug : 1;

		u32 ssao_blur_on : 1;
		u32 ssao_opt_data : 1;
		u32 ssao_half_data : 1;
		u32 ssao_hbao : 1;
		u32 ssao_hdao : 1;
		u32 ssao_ultra : 1;
		u32 hbao_vectorized : 1;

		u32 smapsize : 16;
		u32 depth16 : 1;
		u32 mrt : 1;
		u32 mrtmixdepth : 1;
		u32 fp16_filter : 1;
		u32 fp16_blend : 1;
		u32 albedo_wo : 1; // work-around albedo on less capable HW
		u32 HW_smap : 1;
		u32 HW_smap_PCF : 1;
		u32 HW_smap_FETCH4 : 1;

		u32 HW_smap_FORMAT : 32;

		u32 nvstencil : 1;
		u32 nvdbt : 1;

		u32 nullrt : 1;
		u32 no_ram_textures : 1; // don't keep textures in RAM

		u32 distortion : 1;
		u32 distortion_enabled : 1;

		u32 sunfilter : 1;
		u32 sunstatic : 1;
		u32 sjitter : 1;
		u32 noshadows : 1;
		u32 Tshadows : 1; // transluent shadows
		u32 disasm : 1;
		u32 advancedpp : 1; //	advanced post process (DOF, SSAO, volumetrics, etc.)
		u32 volumetricfog : 1;

		u32 dx10_msaa : 1; //	DX10.0 path
		u32 dx10_msaa_hybrid : 1; //	DX10.0 main path with DX10.1 A-test msaa allowed
		u32 dx10_msaa_opt : 1; //	DX10.1 path
		u32 dx10_sm4_1 : 1; //	DX10.1 path
		u32 dx10_msaa_alphatest : 2; //	A-test mode
		u32 dx10_msaa_samples : 4;

		u32 dx10_minmax_sm : 2;
		u32 dx10_minmax_sm_screenarea_threshold;

		u32 dx11_enable_tessellation : 1;

		u32 forcegloss : 1;
		u32 forceskinw : 1;

		// HDR10
		u32 dx11_hdr10 : 1;

		float forcegloss_v;
	} o;

	struct _stats
	{
		u32 l_total, l_visible;
		u32 l_shadowed, l_unshadowed;
		s32 s_used, s_merged, s_finalclip;
		u32 o_queries, o_culled;
		u32 ic_total, ic_culled;
	} stats;

public:
	bool is_sun();
	// Sector detection and visibility
	CSector* pLastSector;
	Fvector vLastCameraPos;
	u32 uLastLTRACK;
	xr_vector<IRender_Portal*> Portals;
	xr_vector<IRender_Sector*> Sectors;
	xrXRC Sectors_xrc;
	CDB::MODEL* rmPortals;
	CHOM HOM;
	R_occlusion HWOCC;

	// Global vertex-buffer container
	xr_vector<FSlideWindowItem> SWIs;
	xr_vector<ref_shader> Shaders;
	typedef svector<D3DVERTEXELEMENT9,MAXD3DDECLLENGTH + 1> VertexDeclarator;
	xr_vector<VertexDeclarator> nDC, xDC;
	xr_vector<ID3DVertexBuffer*> nVB, xVB;
	xr_vector<ID3DIndexBuffer*> nIB, xIB;
	xr_vector<dxRender_Visual*> Visuals;
	CPSLibrary PSLibrary;

	CDetailManager* Details;
	CModelPool* Models;
	CWallmarksEngine* Wallmarks;

	shared_str terrain_textures[4];
	CRenderTarget* Target; // Render-target

	CLight_DB Lights;
	CLight_Compute_XFORM_and_VIS LR;
	xr_vector<light*> Lights_LastFrame;
	SMAP_Allocator LP_smap_pool;
	light_Package LP_normal;
	light_Package LP_pending;

	xr_vector<Fbox3,render_alloc<Fbox3>> main_coarse_structure;

	shared_str c_sbase;
	shared_str c_lmaterial;
	float o_hemi;
	float o_hemi_cube[CROS_impl::NUM_FACES];
	float o_sun;
	bool o_hotness_own = false;
	ID3DQuery* q_sync_point[CHWCaps::MAX_GPUS];
	u32 q_sync_count;

	bool m_bMakeAsyncSS;
	bool m_bFirstFrameAfterReset; // Determines weather the frame is the first after resetting device.
	xr_vector<sun::cascade> m_sun_cascades;

private:
	bool m_driverConcurrentCreates;
	HANDLE m_resourceCreationSemaphore;
	bool m_vramBudgetEnabled;
	bool m_vramPressure;
	u32 m_resourceCreationLaneLimit;
	u32 m_vramNextPollTime;
	u32 m_vramNextTrimTime;
	u64 m_vramBudget;
	u64 m_vramUsage;
	IDXGIAdapter3* m_vramAdapter;

	struct StaticVisibilityItem
	{
		CSector* sector;
		dxRender_Visual* root;
	};

	struct DynamicVisibilityItem
	{
		IRenderable* renderable;
		CFrustum* frustum;
	};

	struct ForwardDynamicVisibilityItem
	{
		IRenderable* renderable;
		CFrustum frustum;
	};

	struct HudLightState
	{
		light* source;
		Fvector position;
		Fvector direction;
	};

	enum { SUN_CASCADE_GATHER_COUNT = 3 };

	struct SunCascadePrepared
	{
		CFrustum frustum;
		Fmatrix xform;
		Fvector cop;
		bool valid;

		SunCascadePrepared() : valid(false) {}
	};

	struct SunSectorGather
	{
		CSector* sector;
		dxRender_Visual* root;
		xr_vector<CFrustum> frustums[SUN_CASCADE_GATHER_COUNT];
		u32 cascade_mask;

		SunSectorGather() : sector(0), root(0), cascade_mask(0) {}
	};

	struct SunStaticCaster
	{
		dxRender_Visual* visual;
		u32 cascade_mask;
	};

	struct SunStaticFallback
	{
		dxRender_Visual* visual;
		u32 sector_index;
		u32 cascade_mask;
		u32 fully_visible_mask;
	};

	struct SunLodCaster
	{
		dxRender_Visual* visual;
		u32 cascade_mask;
		float distance;
		float ssa;
	};

	struct SunDynamicCaster
	{
		ISpatial* spatial;
		u32 sector_index;
		u32 cascade_mask;
	};

	// What add_Static()/add_leafs_Static() would do, recorded off the main thread and
	// replayed by it in the same order (record_Static).
	struct StaticOp
	{
		enum Kind : u32 { insert, lod, add_static, add_leafs };
		Kind kind;
		u32 planes;
		dxRender_Visual* visual;
		const CFrustum* view;
		float distance;
		float ssa;
	};

	// A shadowed light face prepared before the faces are drawn: the portal traversal
	// snapshot, its static casters and the renderables seen through its sectors.
	struct ShadowFaceSector
	{
		CSector* sector;
		u32 first; // into ShadowFace::frustums
		u32 count;
	};

	struct ShadowFaceDynamic
	{
		ISpatial* spatial;
		const CFrustum* view;
	};

	struct ShadowFace
	{
		light* L;
		IRender_Sector* sector;
		bool with_static;
		CFrustum view;
		xr_vector<CFrustum> frustums;
		xr_vector<ShadowFaceSector> sectors;
		xr_vector<StaticOp> statics;
		xr_vector<ISpatial*> spatials;
		xr_vector<ShadowFaceDynamic> dynamics;
	};

	// Reused render-thread scratch. Keeping these buffers bounded avoids repeated
	// per-frame map/vector allocations without pinning one pathological frame forever.
	xr_vector<HudLightState> m_hudLightStateScratch;
	xr_vector<light*> m_shadowRefactorScratch;
	xr_vector<light*> m_shadowSpotScratch;

	// Light shadow cache: Target->rt_smap_cache, two atlas pages side by side, is split
	// into 128x128 cells (64x32 at most); a light face owns a square of them as large as
	// its map.
	enum { SMAP_CACHE_CELL = 128, SMAP_CACHE_GRID = 64 };
	light* m_smapCacheOwner[SMAP_CACHE_GRID * SMAP_CACHE_GRID / 2] = {};
	bool smap_cache_acquire(light* L);
	bool smap_cache_reusable(light* L);
	bool build_cached_shadow(ShadowFace& face, bool& svis_open);

	// Faces of the render_lights() call in progress, indexed like its v_shadowed.
	xr_vector<ShadowFace> m_shadowFaces;
	u32 m_shadowFacesUsed = 0;
	void prepare_shadow_faces(xr_vector<light*>& faces, bool shadow_cache);
	void gather_shadow_face(u32 index);
	void render_shadow_face(ShadowFace& face, BOOL _dynamic, BOOL _static);

	// Visibility is collected before any renderable submits packets to dsgraph.
	// clear() keeps capacity, avoiding per-frame allocator traffic.
	xr_vector<StaticVisibilityItem> m_staticVisibility;
	xr_vector<DynamicVisibilityItem> m_dynamicVisibility;
	// Shadow/light traversals overwrite sector frustums before the forward pass.
	// Keep an owning camera-pass snapshot so transparent/priority-1 submission can
	// reuse the exact visible set without retaining pointers into mutable sectors.
	xr_vector<ForwardDynamicVisibilityItem> m_forwardDynamicVisibility;
	u32 m_forwardDynamicVisibilityFrame;
	bool m_forwardDynamicVisibilityValid;

	// Sun-shadow gather-once scratch. The three cascade frustums are prepared
	// first, static hierarchy traversal is shared, and the spatial octree is
	// queried once with a cascade bit-mask result. No data survives the frame.
	SunCascadePrepared m_sunPrepared[SUN_CASCADE_GATHER_COUNT];
	xr_vector<SunSectorGather> m_sunSectorGather;
	u32 m_sunSectorGatherUsed = 0;
	xr_unordered_flat_map<CSector*, u32> m_sunSectorGatherIndex;
	xr_vector<SunStaticCaster> m_sunStaticCasters;
	xr_vector<SunStaticFallback> m_sunStaticFallback;
	xr_vector<SunLodCaster> m_sunLodCasters;
	xr_vector<ISpatialFrustumMask> m_sunSpatialGather;
	xr_vector<SunDynamicCaster> m_sunDynamicCasters;
	CSector* m_sunLargestSector = nullptr;

	// One transform and visibility history per independently updated depth map.
	struct SunCascadeCache
	{
		Fmatrix xform;
		Fvector camera, view, sun;
		float fov, size;
		u32 frame;
		bool valid, reset_chain;
	};
	SunCascadeCache m_sunCache[SUN_CASCADE_GATHER_COUNT] = {};
	bool m_sunUseMap[SUN_CASCADE_GATHER_COUNT] = {};
	bool m_sunReuse[SUN_CASCADE_GATHER_COUNT] = {};
	xr_vector<u16> m_sunCrows[SUN_CASCADE_GATHER_COUNT];
	bool m_sunStarted = false; // start_sun_cascades() ran for this frame's sun
	bool m_sunShafts = false, m_sunLastChain = false; // the far fit chain is reset while sunshafts are drawn
	bool m_sunGathered = false; // the cascades saw sectors
	bool m_sunStaticJob = false; // their static walk runs on a worker


	void initialize_resource_policy();
	// notify_resource_manager must be false when called from ~CRender(): the destructor
	// runs from the CRT atexit table, when Device.m_pRender is already null/destroyed.
	void destroy_resource_policy(bool notify_resource_manager = true);
	void update_video_memory_budget();
	void trim_video_memory_caches(bool hard_pressure);

	// Loading / Unloading
	void LoadBuffers(CStreamReader* fs, BOOL _alternative);
	void LoadVisuals(IReader* fs);
	void LoadLights(IReader* fs);
	void LoadPortals(IReader* fs);
	void LoadSectors(IReader* fs);
	void LoadSWIs(CStreamReader* fs);
	void Load3DFluid();

	BOOL add_Dynamic(dxRender_Visual* pVisual, u32 planes); // normal processing
	void add_Static(dxRender_Visual* pVisual, u32 planes);
	void add_Static_MultiFrustum(dxRender_Visual* pVisual, const xr_vector<CFrustum>& frustums,
		const u32* masks, u32 mask_count);
	void gather_sun_static(dxRender_Visual* pVisual, u32 sector_index, u32 cascade_mask, u32 fully_visible_mask);
	void record_Static(dxRender_Visual* pVisual, const CFrustum& view, u32 planes, xr_vector<StaticOp>& out);
	void record_leafs_Static(dxRender_Visual* pVisual, const CFrustum& view, xr_vector<StaticOp>& out);
	void record_lod(dxRender_Visual* pVisual, const CFrustum& view, xr_vector<StaticOp>& out);
	void replay_Static(const xr_vector<StaticOp>& ops);

	// Main view statics on the workers: the subtrees under the top of every sector root are recorded in parallel
	// while this thread finds the visible dynamic objects, then replayed in their order.
	struct MainStaticItem
	{
		dxRender_Visual* visual;
		const CFrustum* view; // the first of views frustums in a row
		u32 views;
		u32 planes;
		bool leafs; // under a fully visible hierarchy: add_leafs_Static
	};
	xr_vector<MainStaticItem> m_mainStaticItems;
	xr_vector<xr_vector<StaticOp>> m_mainStaticOps;
	void expand_main_static(dxRender_Visual* pVisual, const CFrustum& view, u32 planes, bool leafs, u32 depth);
	void start_main_statics(); // after the portal traversal of the main view
	void finish_main_statics();
	// Calls (this->*work)(i) for every i < count on the job workers and this thread, only here when task is off.
	void run_parallel(u32 count, void (CRender::*work)(u32), mt_tasks::task task);
	void prepare_sun_cascade(u32 cascade_ind, const Fmatrix& viewport, const Fmatrix& viewport_inverse);
	void start_sun_casters(CSector* cull_sector);
	void finish_sun_casters();
	void submit_sun_cascade_casters(u32 cascade_ind);
	void add_leafs_Dynamic(dxRender_Visual* pVisual); // if detected node's full visibility
	void add_leafs_Static(dxRender_Visual* pVisual); // if detected node's full visibility

public:
	void record_main_static(u32 index); // a worker lane of start_main_statics
	IRender_Sector* rimp_detectSector(Fvector& P, Fvector& D);
	void render_main(Fmatrix& mCombined, bool _fportals);
	void add_Static_MultiFrustum(dxRender_Visual* pVisual, const xr_vector<CFrustum>& frustums);
	void render_forward();
	void render_Reticle();
	void render_smap_direct(Fmatrix& mCombined);
	void render_indirect(light* L);
	void render_lights(light_Package& LP);
	void smap_cache_release(light* L);
	void smap_cache_invalidate();
	void render_sun();
	void render_sun_near();
	void render_sun_filtered();
	void render_menu();
	void render_rain();

	void render_sun_cascade(u32 cascade_ind, CSector* cull_sector);
	void init_cacades();
	void start_sun_cascades(); // after the main view
	void render_sun_cascades();
	void gather_sun_statics(); // a worker lane of start_sun_casters

public:
	ShaderElement* rimp_select_sh_static(dxRender_Visual* pVisual, float cdist_sq);
	ShaderElement* rimp_select_sh_dynamic(dxRender_Visual* pVisual, float cdist_sq);
	D3DVERTEXELEMENT9* getVB_Format(int id, BOOL _alt = FALSE);
	ID3DVertexBuffer* getVB(int id, BOOL _alt = FALSE);
	ID3DIndexBuffer* getIB(int id, BOOL _alt = FALSE);
	FSlideWindowItem* getSWI(int id);
	IRender_Portal* getPortal(int id);
	IRender_Sector* getSectorActive();
	IRenderVisual* model_CreatePE(LPCSTR name);
	IRender_Sector* detectSector(const Fvector& P, Fvector& D);
	int translateSector(IRender_Sector* pSector);

	// HW-occlusion culling
	IC u32 occq_begin(R_occlusion::occq_id& ID) { return HWOCC.occq_begin(ID); }
	IC void occq_end(R_occlusion::occq_id& ID) { HWOCC.occq_end(ID); }
	IC R_occlusion::occq_result occq_get(R_occlusion::occq_id& ID) { return HWOCC.occq_get(ID); }
	IC bool occq_try_get(R_occlusion::occq_id& ID, R_occlusion::occq_result& fragments) { return HWOCC.occq_try_get(ID, fragments); }
	IC void occq_cancel(R_occlusion::occq_id& ID) { HWOCC.occq_cancel(ID); }

	ICF void apply_object(IRenderable* O)
	{
		RCache.bus_object.apply(O);
		o_hotness_own = false;
		if (0 == O) return;
		if (0 == O->renderable_ROS()) return;
		CROS_impl& LT = *((CROS_impl*)O->renderable_ROS());
		LT.update_smooth(O);
		o_hemi = 0.75f * LT.get_hemi();
		//o_hemi						= 0.5f*LT.get_hemi			()	;
		o_sun = 0.75f * LT.get_sun();
		//--DSR-- HeatVision_start
		float hotness = O->GetHotness();
		o_hotness_own = ShaderBus::object_hotness(O->renderable.bus_values, hotness);
		RCache.hemi.set_hotness(hotness, O->GetTransparency(), 0.f, 0.f);			//--DSR-- HeatVision
		RCache.hemi.set_glowing(															//--DSR-- SilencerOverheat
			sil_glow_color.x, 
			sil_glow_color.y,
			sil_glow_color.z, O->GetGlowing());
		//--DSR-- HeatVision_end
		CopyMemory(o_hemi_cube, LT.get_hemi_cube(), CROS_impl::NUM_FACES*sizeof(float));
	}

	IC void apply_lmaterial(R_constant* C)
	{
		RCache.bus_object.apply_static();
		const bool hotness_own = o_hotness_own;
		o_hotness_own = false;
		if (0 == C) return;
		VERIFY(RC_dest_sampler == C->destination);
		VERIFY(RC_dx10texture == C->type);
		CTexture* T = RCache.get_ActiveTexture(u32(C->samp.index));
		VERIFY(T);
		float mtl = T ? T->m_material : 0.f;
#ifdef	DEBUG
        if (ps_r2_ls_flags.test(R2FLAG_GLOBALMATERIAL))	mtl=ps_r2_gmaterial;
#endif
		if (!hotness_own && !(T && T->m_is_hot))										//--DSR-- HeatVision
			RCache.hemi.set_hotness(0.f, 0.f, 0.f, 0.f);
		if (!(T && T->m_is_glowing))									//--DSR-- SilencerOverheat
			RCache.hemi.set_glowing(0.f, 0.f, 0.f, 0.f);

		RCache.hemi.set_material(o_hemi, o_sun, 0, (mtl < 5 ? (mtl + .5f) / 4.f : mtl));
		RCache.hemi.set_pos_faces(o_hemi_cube[CROS_impl::CUBE_FACE_POS_X],
		                          o_hemi_cube[CROS_impl::CUBE_FACE_POS_Y],
		                          o_hemi_cube[CROS_impl::CUBE_FACE_POS_Z]);
		RCache.hemi.set_neg_faces(o_hemi_cube[CROS_impl::CUBE_FACE_NEG_X],
		                          o_hemi_cube[CROS_impl::CUBE_FACE_NEG_Y],
		                          o_hemi_cube[CROS_impl::CUBE_FACE_NEG_Z]);
	}

	IC void apply_lmaterial()
	{
		apply_lmaterial(RCache.get_c(c_sbase)); // get sampler
	}

public:
	// feature level
	virtual GenerationLevel get_generation() { return IRender_interface::GENERATION_R2; }

	virtual bool is_sun_static() { return o.sunstatic; }
	// Preserve the historical value expected by existing Anomaly/GAMMA scripts.
	virtual DWORD get_dx_level() { return 0x000A0001; }

	// Loading / Unloading
	virtual void create();
	virtual void destroy();
	virtual void reset_begin();
	virtual void reset_end();

	virtual void level_Load(IReader*);
	virtual void level_Unload();

	ID3DBaseTexture* texture_load(LPCSTR fname, u32& msize, bool bStaging = false, u32* top_mips_skipped = nullptr);
	void texture_unload(ID3DBaseTexture* surface); // before the caller releases what texture_load returned
	ID3DBaseTexture* texture_staged_shared(ID3DBaseTexture* staging); // the GPU copy of the same image, if any
	ID3DBaseTexture* texture_staged_publish(ID3DBaseTexture* staging, ID3DBaseTexture* target);
	bool system_memory_pressure();
	void texture_transcode_stop(); // waits for the background encoder
	virtual HRESULT shader_compile(
		LPCSTR name,
		DWORD const* pSrcData,
		UINT SrcDataLen,
		LPCSTR pFunctionName,
		LPCSTR pTarget,
		DWORD Flags,
		void*& result);

	// Information
	virtual void Statistics(CGameFont* F);
	u32 resource_creation_lane_limit() const { return m_resourceCreationLaneLimit; }
	bool driver_concurrent_creates() const { return m_driverConcurrentCreates; }
	bool acquire_worker_resource_creation_lane();
	void release_worker_resource_creation_lane();
	virtual LPCSTR getShaderPath() { return "r3\\"; }
	virtual ref_shader getShader(int id);
	virtual IRender_Sector* getSector(int id);
	virtual IRenderVisual* getVisual(int id);
	virtual IRender_Sector* detectSector(const Fvector& P);
	virtual IRender_Target* getTarget();

	// Main 
	virtual void flush();
	virtual void set_Object(IRenderable* O);
	virtual void add_Occluder(Fbox2& bb_screenspace); // mask screen region as oclluded
	virtual void add_Visual(IRenderVisual* V); // add visual leaf	(no culling performed at all)
	virtual void add_Geometry(IRenderVisual* V); // add visual(s)	(all culling performed)

	// wallmarks
	// demonized: add user defined rotation to wallmark
	virtual void add_StaticWallmark(ref_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V, float ttl = 0.f, bool ignore_opt = false, bool random_rotation = true);
	virtual void add_StaticWallmark(ref_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V, float ttl, bool ignore_opt, float rotation);
	virtual void add_StaticWallmark(IWallMarkArray* pArray, const Fvector& P, float s, CDB::TRI* T, Fvector* V, float ttl = 0.f, bool ignore_opt = false, bool random_rotation = true);
	virtual void add_StaticWallmark(IWallMarkArray* pArray, const Fvector& P, float s, CDB::TRI* T, Fvector* V, float ttl, bool ignore_opt, float rotation);

	virtual void add_StaticWallmark(const wm_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V);
	virtual void clear_static_wallmarks();
	virtual void add_SkeletonWallmark(intrusive_ptr<CSkeletonWallmark> wm);
	virtual void add_SkeletonWallmark(const Fmatrix* xf, CKinematics* obj, ref_shader& sh, const Fvector& start,
	                                  const Fvector& dir, float size, float ttl = 0.f, bool ignore_opt = false);
	virtual void add_SkeletonWallmark(const Fmatrix* xf, IKinematics* obj, IWallMarkArray* pArray, const Fvector& start,
	                                  const Fvector& dir, float size, float ttl = 0.f, bool ignore_opt = false);

	//
	virtual IBlender* blender_create(CLASS_ID cls);
	virtual void blender_destroy(IBlender* &);

	//
	virtual IRender_ObjectSpecific* ros_create(IRenderable* parent);
	virtual void ros_destroy(IRender_ObjectSpecific* &);

	// Lighting
	virtual IRender_Light* light_create();
	virtual IRender_Glow* glow_create();

	// Models
	virtual IRenderVisual* model_CreateParticles(LPCSTR name);
	virtual IRender_DetailModel* model_CreateDM(IReader* F);
	virtual IRenderVisual* model_Create(LPCSTR name, IReader* data = 0);
	virtual IRenderVisual* model_CreateChild(LPCSTR name, IReader* data);
	virtual IRenderVisual* model_Duplicate(IRenderVisual* V);
	virtual void model_Delete(IRenderVisual* & V, BOOL bDiscard);
	virtual void model_Delete(IRender_DetailModel* & F);
	virtual void model_Logging(BOOL bEnable) { Models->Logging(bEnable); }
	virtual void models_Prefetch();
	virtual void models_PrefetchOne(LPCSTR name, bool assert = true);
	virtual void models_PrepareHud(LPCSTR name, bool imminent = false);
	virtual void models_Clear(BOOL b_complete);
	virtual bool models_Exists(LPCSTR name);

	// anglobes: Sun Values
	virtual Fvector GetSunPosition()
	{
		static Fvector default_pos = { 0, 0, 0 };
		light* sun = (light*)Lights.sun_adapted._get();
		if (!sun)
			return default_pos;
		return sun->position;
	};
	virtual Fcolor GetSunColor()
	{
		static Fcolor default_color = { 0.0f, 0.0f, 0.0f, 0.0f };
		light* sun = (light*)Lights.sun_adapted._get();
		if (!sun)
			return default_color;
		return sun->color;
	};
	virtual float GetSunIntensity()
	{
		static float default_intensity = 0.0f;
		light* sun = (light*)Lights.sun_adapted._get();
		if (!sun)
			return default_intensity;
		return sun->color.intensity();
	};
	virtual bool IsSun()
	{
		return is_sun();
	};

	//antglobes: Selective DDS Screenshot
	virtual void TakeScreenshot(LPCSTR path, Fvector2 dimensions, DxEncoding encoding = eDXE_A8R8G8B8);

	// Occlusion culling
	virtual BOOL occ_visible(vis_data& V);
	virtual BOOL occ_visible(Fbox& B);
	virtual BOOL occ_visible(sPoly& P);

	// Main
	virtual void Calculate();
	virtual void Render();
	float UI3DIconAspect() override;
	bool GetUI3DIconAtlasInfo(u32& width, u32& height, float& resolution) override;
	bool BeginUI3DIconAtlas() override;
	void EndUI3DIconAtlas() override;
	void DrawUI3DIcon(const xr_vector<UI3DIconModel>& models, u32 color, const Irect* atlas_clip) override;
	virtual void Screenshot(ScreenshotMode mode = SM_NORMAL, LPCSTR name = 0);
	virtual void Screenshot(ScreenshotMode mode, CMemoryWriter& memory_writer);
	virtual void ScreenshotAsyncBegin();
	virtual void ScreenshotAsyncEnd(CMemoryWriter& memory_writer);
	virtual void _BCL OnFrame();

	// Particles
	virtual void ExportParticles();
	virtual void ImportParticles();

	// Render mode
	virtual void rmNear();
	virtual void rmFar();
	virtual void rmNormal();
	virtual u32 active_phase() { return phase; }; //Swartz: actor shadow
	void RenderToTarget(RRT target) override;
	// Constructor/destructor/loader
	CRender();
	virtual ~CRender();

	void addShaderOption(const char* name, const char* value);
	void clearAllShaderOptions() { m_ShaderOptions.clear(); }

private:
	xr_vector<D3D_SHADER_MACRO> m_ShaderOptions;

protected:
	virtual void ScreenshotImpl(ScreenshotMode mode, LPCSTR name, CMemoryWriter* memory_writer);

private:
	FS_FileSet m_file_set;
};

extern CRender RImplementation;
