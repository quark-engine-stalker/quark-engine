// WallmarksEngine.cpp: implementation of the CWallmarksEngine class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include "WallmarksEngine.h"

#include "../../xrEngine/xr_object.h"
#include "../../xrEngine/x_ray.h"
#include "../../xrEngine/GameFont.h"
#include "SkeletonCustom.h"

float wallmark_range_static = 100.f;
float wallmark_range_skeleton = 50.f;

namespace WallmarksEngine
{
	struct wm_slot
	{
		typedef CWallmarksEngine::StaticWMVec StaticWMVec;
		ref_shader shader;
		StaticWMVec static_items;
		xr_vector<intrusive_ptr<CSkeletonWallmark>> skeleton_items;
		u32 skeleton_prepared = 0; // these first items are in skin_verts, in order, from skeleton_offset
		u32 skeleton_offset = 0;

		explicit wm_slot(const ref_shader& sh)
			: shader(sh)
		{
			static_items.reserve(256);
			// Dynamic wallmarks are sparse across persistent shader slots. Keep a
			// small per-slot buffer and reuse it instead of rebuilding every slot's
			// storage from a shared arena on every render frame.
			skeleton_items.reserve(16);
		}
	};
}

// #include "xr_effsun.h"

const float W_DIST_FADE = 15.f;
const float W_DIST_FADE_SQR = W_DIST_FADE * W_DIST_FADE;
const float I_DIST_FADE_SQR = 1.f / W_DIST_FADE_SQR;
const int MAX_TRIS = 1024 * 16;
const size_t WALLMARK_POOL_RETAIN_COUNT = 256;
const size_t WALLMARK_VERTEX_RETAIN_LIMIT = 2048;
const u32 WALLMARK_SCRATCH_FACE_RETAIN_LIMIT = 4096;

IC bool operator ==(const CWallmarksEngine::wm_slot* slot, const ref_shader& shader) { return slot->shader == shader; }

CWallmarksEngine::wm_slot* CWallmarksEngine::FindSlot(ref_shader shader)
{
	WMSlotVecIt it = std::find(marks.begin(), marks.end(), shader);
	return (it != marks.end()) ? *it : 0;
}

CWallmarksEngine::wm_slot* CWallmarksEngine::AppendSlot(ref_shader shader)
{
	marks.push_back(xr_new<wm_slot>(shader));
	return marks.back();
}

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

CWallmarksEngine::CWallmarksEngine()
#ifdef PROFILE_CRITICAL_SECTIONS
	:lock(MUTEX_PROFILE_ID(CWallmarksEngine))
#endif // PROFILE_CRITICAL_SECTIONS
{
	static_pool.reserve(256);
	marks.reserve(256);
	xrc.r_reserve(256);
	sml_collector.reserve(768, 256);
	sml_adjacency.reserve(768);
	hGeom.create(FVF::F_LIT, RCache.Vertex.Buffer(), NULL);
}

CWallmarksEngine::~CWallmarksEngine()
{
	skin_finish();
	clear();
	hGeom.destroy();
}

void CWallmarksEngine::clear()
{
	skin_finish();
	{
		for (WMSlotVecIt p_it = marks.begin(); p_it != marks.end(); p_it++)
		{
			for (StaticWMVecIt m_it = (*p_it)->static_items.begin(); m_it != (*p_it)->static_items.end(); m_it++)
				static_wm_destroy(*m_it);
			xr_delete(*p_it);
		}
		marks.clear();
	}
	{
		for (u32 it = 0; it < static_pool.size(); it++)
			xr_delete(static_pool[it]);
		static_pool.clear();
	}
}

// allocate
CWallmarksEngine::static_wallmark* CWallmarksEngine::static_wm_allocate()
{
	static_wallmark* W = 0;
	if (static_pool.empty()) W = xr_new<static_wallmark>();
	else
	{
		W = static_pool.back();
		static_pool.pop_back();
	}

	W->m_fTimeStart = RDEVICE.fTimeGlobal;
	W->m_fTimeEnd = ps_r__WallmarkTTL * 15.f;
	W->verts.clear();
	return W;
}

// destroy
void CWallmarksEngine::static_wm_destroy(CWallmarksEngine::static_wallmark* W)
{
	if (W->verts.capacity() > WALLMARK_VERTEX_RETAIN_LIMIT)
		W->verts.clear_and_free();
	else
		W->verts.clear_not_free();

	if (static_pool.size() < WALLMARK_POOL_RETAIN_COUNT)
		static_pool.push_back(W);
	else
		xr_delete(W);
}

// render
void CWallmarksEngine::static_wm_render(CWallmarksEngine::static_wallmark* W, FVF::LIT*& V, u32 first, u32 count)
{
	float a = W->TimeEnd() == -1.f ? 0.f : (RDEVICE.fTimeGlobal - W->TimeStart()) / W->TimeEnd();
	int aC = iFloor(a * 255.f);
	clamp(aC, 0, 255);
	u32 C = color_rgba(128, 128, 128, aC);
	const FVF::LIT* S = W->verts.data() + first;
	const FVF::LIT* E = S + count;
	for (; S != E; S++, V++)
	{
		V->p.set(S->p);
		V->color = C;
		V->t.set(S->t);
	}
}

//--------------------------------------------------------------------------------
void CWallmarksEngine::RecurseTri(u32 t, Fmatrix& mView, CWallmarksEngine::static_wallmark& W)
{
	CDB::TRI* T = sml_collector.getT() + t;
	if (T->dummy) return;
	T->dummy = 0xffffffff;

	// Some vars
	u32* v_ids = T->verts;
	Fvector* v_data = sml_collector.getV();
	sml_poly_src.clear();
	sml_poly_src.push_back(v_data[v_ids[0]]);
	sml_poly_src.push_back(v_data[v_ids[1]]);
	sml_poly_src.push_back(v_data[v_ids[2]]);
	sml_poly_dest.clear();

	sPoly* P = sml_clipper.ClipPoly(sml_poly_src, sml_poly_dest);

	//. todo
	// uv_gen = mView * []
	// UV = pos*uv_gen

	if (P)
	{
		// Create vertices and triangulate poly (tri-fan style triangulation)
		FVF::LIT V0, V1, V2;
		Fvector UV;

		mView.transform_tiny(UV, (*P)[0]);
		V0.set((*P)[0], 0, (1 + UV.x) * .5f, (1 - UV.y) * .5f);
		mView.transform_tiny(UV, (*P)[1]);
		V1.set((*P)[1], 0, (1 + UV.x) * .5f, (1 - UV.y) * .5f);

		for (u32 i = 2; i < P->size(); i++)
		{
			mView.transform_tiny(UV, (*P)[i]);
			V2.set((*P)[i], 0, (1 + UV.x) * .5f, (1 - UV.y) * .5f);
			W.verts.push_back(V0);
			W.verts.push_back(V1);
			W.verts.push_back(V2);
			V1 = V2;
		}

		// recurse
		for (u32 i = 0; i < 3; i++)
		{
			u32 adj = sml_adjacency[3 * t + i];
			if (0xffffffff == adj) continue;
			CDB::TRI* SML = sml_collector.getT() + adj;
			v_ids = SML->verts;

			Fvector test_normal;
			test_normal.mknormal(v_data[v_ids[0]], v_data[v_ids[1]], v_data[v_ids[2]]);
			float cosa = test_normal.dotproduct(sml_normal);
			if (cosa < 0.034899f) continue; // cos(88)
			RecurseTri(adj, mView, W);
		}
	}
}

void CWallmarksEngine::BuildMatrix(Fmatrix& mView, float invsz, const Fvector& from)
{
	// build projection
	Fmatrix mScale;
	Fvector at, up, right, y;
	at.sub(from, sml_normal);
	y.set(0, 1, 0);
	if (_abs(sml_normal.y) > .99f) y.set(1, 0, 0);
	right.crossproduct(y, sml_normal);
	up.crossproduct(sml_normal, right);
	mView.build_camera(from, at, up);
	mScale.scale(invsz, invsz, invsz);
	mView.mulA_43(mScale);
}

// demonized: add user defined rotation to wallmark
void CWallmarksEngine::AddWallmark_internal(CDB::TRI* pTri, const Fvector* pVerts, const Fvector& contact_point,
                                            ref_shader hShader, float sz, float ttl, float rotation)
{
	// query for polygons in bounding box
	// calculate adjacency
	{
		Fbox bb_query;
		Fvector bbc, bbd;
		bb_query.set(contact_point, contact_point);
		bb_query.grow(sz * 2.5f);
		bb_query.get_CD(bbc, bbd);
		xrc.box_options(CDB::OPT_FULL_TEST);
		xrc.box_query(g_pGameLevel->ObjectSpace.GetStaticModel(), bbc, bbd);
		u32 triCount = xrc.r_count();
		if (0 == triCount)
			return;

		const u32 real_tri_count = triCount + 1;
		CDB::TRI* tris = g_pGameLevel->ObjectSpace.GetStaticTris();
		sml_collector.clear();
		sml_collector.reserve(static_cast<size_t>(real_tri_count) * 3u, real_tri_count);
		sml_adjacency.reserve(static_cast<size_t>(real_tri_count) * 3u);
		sml_collector.add_face_packed_D(pVerts[pTri->verts[0]], pVerts[pTri->verts[1]], pVerts[pTri->verts[2]], 0);
		for (u32 t = 0; t < triCount; t++)
		{
			CDB::TRI* T = tris + xrc.r_begin()[t].id;
			if (T == pTri) continue;
			sml_collector.add_face_packed_D(pVerts[T->verts[0]], pVerts[T->verts[1]], pVerts[T->verts[2]], 0);
		}
		sml_collector.calc_adjacency(sml_adjacency);

		if (triCount > WALLMARK_SCRATCH_FACE_RETAIN_LIMIT)
			xrc.r_clear_compact();
		else
			xrc.r_clear();
	}

	// calc face normal
	Fvector N;
	N.mknormal(pVerts[pTri->verts[0]], pVerts[pTri->verts[1]], pVerts[pTri->verts[2]]);
	sml_normal.set(N);

	// build 3D ortho-frustum
	Fmatrix mView, mRot;
	BuildMatrix(mView, 1 / sz, contact_point);
	mRot.rotateZ(deg2rad(rotation));
	mView.mulA_43(mRot);
	sml_clipper.CreateFromMatrix(mView,FRUSTUM_P_LRTB);

	// create wallmark
	static_wallmark* W = static_wm_allocate();
	const size_t wallmark_reserve = _min(static_cast<size_t>(sml_collector.getTS()) * 3u,
		WALLMARK_VERTEX_RETAIN_LIMIT);
	W->verts.reserve(wallmark_reserve);
	if (ttl) W->m_fTimeEnd = ttl;
	RecurseTri(0, mView, *W);

	if (sml_collector.getTS() > WALLMARK_SCRATCH_FACE_RETAIN_LIMIT)
	{
		sml_collector.clear_compact();
		sml_adjacency.clear_and_free();
	}

	// calc sphere
	if (W->verts.size() < 3)
	{
		static_wm_destroy(W);
		return;
	}
	else
	{
		Fbox bb;
		bb.invalidate();

		FVF::LIT* I = &*W->verts.begin();
		FVF::LIT* E = &*W->verts.end();
		for (; I != E; I++) bb.modify(I->p);
		bb.getsphere(W->bounds.P, W->bounds.R);
	}

	//	if (W->bounds.R < 1.f)	
	{
		// search if similar wallmark exists
		wm_slot* slot = FindSlot(hShader);
		if (slot)
		{
			StaticWMVecIt it = slot->static_items.begin();
			StaticWMVecIt end = slot->static_items.end();
			for (; it != end; it++)
			{
				static_wallmark* wm = *it;
				if (wm->bounds.P.similar(W->bounds.P, 0.02f))
				{
					// replace
					static_wm_destroy(wm);
					*it = W;
					return;
				}
			}
		}
		else
		{
			slot = AppendSlot(hShader);
		}

		// no similar - register _new_
		slot->static_items.push_back(W);
	}
	//else
	//{
	//	static_wm_destroy(W);
	//}
}

void CWallmarksEngine::AddWallmark_internal(CDB::TRI* pTri, const Fvector* pVerts, const Fvector& contact_point,
	ref_shader hShader, float sz, float ttl, bool random_rotation)
{
	AddWallmark_internal(pTri, pVerts, contact_point, hShader, sz, ttl, random_rotation ? ::Random.randF(-20.f, 20.f) : 0.f);
}

void CWallmarksEngine::AddStaticWallmark(CDB::TRI* pTri, const Fvector* pVerts, const Fvector& contact_point,
                                         ref_shader hShader, float sz, float ttl, bool ignore_opt, bool random_rotation)
{
	AddStaticWallmark(pTri, pVerts, contact_point, hShader, sz, ttl, ignore_opt, random_rotation ? ::Random.randF(-20.f, 20.f) : 0.f);
}

void CWallmarksEngine::AddStaticWallmark(CDB::TRI* pTri, const Fvector* pVerts, const Fvector& contact_point,
	ref_shader hShader, float sz, float ttl, bool ignore_opt, float rotation)
{
	// optimization cheat: don't allow wallmarks more than 100 m from viewer/actor
	if (!ignore_opt && contact_point.distance_to_sqr(Device.vCameraPosition) > _sqr(wallmark_range_static))
		return;

	// Physics may add wallmarks in parallel with rendering
	lock.Enter();
	AddWallmark_internal(pTri, pVerts, contact_point, hShader, sz, ttl, rotation);
	lock.Leave();
}

void CWallmarksEngine::AddSkeletonWallmark(const Fmatrix* xf, CKinematics* obj, ref_shader& sh, const Fvector& start,
                                           const Fvector& dir, float size, float ttl, bool ignore_opt)
{
	// Lua on the frame job: the render walks the model's wallmarks without the lock, and its phase is not ours to read
	RDEVICE.WaitSceneRendered();
	if (::RImplementation.phase != CRender::PHASE_NORMAL) return;
	// optimization cheat: don't allow wallmarks more than 50 m from viewer/actor
	if (!ignore_opt && xf->c.distance_to_sqr(Device.vCameraPosition) > _sqr(wallmark_range_skeleton)) return;

	VERIFY(obj&&xf&&(size>EPS_L));
	lock.Enter();
	obj->AddWallmark(xf, start, dir, sh, size, ttl);
	lock.Leave();
}

void CWallmarksEngine::AddSkeletonWallmark(intrusive_ptr<CSkeletonWallmark> wm)
{
	if (::RImplementation.phase != CRender::PHASE_NORMAL) return;

	if (!::RImplementation.val_bHUD)
	{
		lock.Enter();
		// search if similar wallmark exists
		wm_slot* slot = FindSlot(wm->Shader());
		if (0 == slot) slot = AppendSlot(wm->Shader());
		// no similar - register _new_
		slot->skeleton_items.push_back(wm);
#ifdef	DEBUG
		wm->used_in_render	= Device.dwFrame;
#endif
		lock.Leave();
	}
}

void CWallmarksEngine::skin_chunks(void* context)
{
	constexpr u32 chunk = 8;
	CWallmarksEngine& self = *static_cast<CWallmarksEngine*>(context);
	mt_tasks::lane_time time(mt_tasks::wallmark_skin);
	const u32 count = u32(self.skin_jobs.size());
	for (;;)
	{
		const u32 begin = u32(InterlockedExchangeAdd(&self.skin_next, LONG(chunk)));
		if (begin >= count)
			return;
		const u32 end = _min(begin + chunk, count);
		for (u32 index = begin; index < end; ++index)
		{
			const skin_job& job = self.skin_jobs[index];
			FVF::LIT* const first = self.skin_verts.data() + job.offset;
			FVF::LIT* verts = first;
			try
			{
				job.wallmark->Parent()->RenderWallmark(job.wallmark, verts, 0, job.wallmark->VCount() / 3);
			}
			catch (...)
			{
				Msg("! Failed to render dynamic wallmark");
				verts = first;
			}
			// The range is taken already: whatever was not written becomes degenerate triangles.
			const u32 written = u32(verts - first);
			const u32 size = job.wallmark->VCount();
			if (written < size)
				ZeroMemory(first + written, (size - written) * sizeof(FVF::LIT));
		}
	}
}

void CWallmarksEngine::skin_finish()
{
	if (skin_jobs.empty())
		return;
	skin_chunks(this); // what the pool has not started yet
	xr_jobs::wait_own(skin_group); // see CRender::run_parallel
	skin_jobs.clear_not_free();
}

void CWallmarksEngine::PrepareSkeletonWallmarks()
{
	constexpr u32 verts_per_lane = 1500;
	skin_finish();
	if (xr_jobs::worker_count() == 0)
		return;

	u32 total = 0;
	lock.Enter();
	for (wm_slot* slot : marks)
	{
		slot->skeleton_offset = total;
		slot->skeleton_prepared = u32(slot->skeleton_items.size());
		for (const intrusive_ptr<CSkeletonWallmark>& wallmark : slot->skeleton_items)
		{
			if (wallmark)
				skin_jobs.push_back({wallmark, total});
			total += wallmark ? wallmark->VCount() : 0;
		}
	}
	lock.Leave();

	// Switched off, through the reset below: a mark left prepared would be drawn from the last frame's vertices.
	const u32 lanes = mt_tasks::on(mt_tasks::wallmark_skin) ?
		_min(xr_jobs::available_thread_count(), total / verts_per_lane) : 0;
	mt_tasks::lanes(mt_tasks::wallmark_skin, lanes);
	if (lanes == 0)
	{
		skin_jobs.clear_not_free();
		lock.Enter();
		for (wm_slot* slot : marks)
			slot->skeleton_prepared = 0;
		lock.Leave();
		return;
	}

	if (skin_verts.size() < total)
		skin_verts.resize(total);
	skin_next = 0;
	xr_jobs::submit_many(&CWallmarksEngine::skin_chunks, this, lanes, &skin_group, xr_jobs::priority::high);
}

extern float r_ssaDISCARD;
ICF void BeginStream(ref_geom& hGeom, u32& w_offset, FVF::LIT*& w_verts, FVF::LIT*& w_start)
{
	w_offset = 0;
	w_verts = (FVF::LIT*)RCache.Vertex.Lock(MAX_TRIS * 3, hGeom->vb_stride, w_offset);
	w_start = w_verts;
}

ICF void FlushStream(ref_geom& hGeom, ref_shader& shader, u32& w_offset, FVF::LIT*& w_verts, FVF::LIT*& w_start,
                     BOOL bSuppressCull)
{
	u32 w_count = u32(w_verts - w_start);
	RCache.Vertex.Unlock(w_count, hGeom->vb_stride);
	if (w_count)
	{
		RCache.set_Shader(shader);
		RCache.set_Geometry(hGeom);
		if (bSuppressCull) RCache.set_CullMode(CULL_NONE);
		RCache.Render(D3DPT_TRIANGLELIST, w_offset, w_count / 3);
		if (bSuppressCull) RCache.set_CullMode(CULL_CCW);
		if (g_bEnableStatGather)
			Device.Statistic->RenderDUMP_WMT_Count += w_count / 3;
	}
}

void CWallmarksEngine::Render()
{
	//	if (marks.empty())			return;
	// Projection and xform
	float _43 = Device.mProject._43;
	Device.mProject._43 -= ps_r__WallmarkSHIFT;
	RCache.set_xform_world(Fidentity);
	RCache.set_xform_project(Device.mProject);

	Fmatrix mSavedView = Device.mView;
	Fvector mViewPos;
	mViewPos.mad(Device.vCameraPosition, Device.vCameraDirection, ps_r__WallmarkSHIFT_V);
	Device.mView.build_camera_dir(mViewPos, Device.vCameraDirection, Device.vCameraTop);
	RCache.set_xform_view(Device.mView);

	Device.Statistic->RenderDUMP_WM.Begin();
	Device.Statistic->RenderDUMP_WMS_Count = 0;
	Device.Statistic->RenderDUMP_WMD_Count = 0;
	Device.Statistic->RenderDUMP_WMT_Count = 0;

	float ssaCLIP = r_ssaDISCARD / 4;

	skin_finish();
	lock.Enter(); // Physics may add wallmarks in parallel with rendering

	for (WMSlotVecIt slot_it = marks.begin(); slot_it != marks.end(); ++slot_it)
	{
		wm_slot* slot = *slot_it;
		u32 w_offset;
		FVF::LIT *w_verts, *w_start;

		// A single mark can be larger than a stream lock. Split it on triangle boundaries.
		auto write_bounded = [&](u32 total, BOOL suppress_cull, auto&& write)
		{
			constexpr u32 max_vertices = MAX_TRIS * 3;
			VERIFY(total % 3 == 0);
			for (u32 first = 0; first < total;)
			{
				const u32 count = _min(total - first, max_vertices);
				if (count > max_vertices - u32(w_verts - w_start))
				{
					FlushStream(hGeom, slot->shader, w_offset, w_verts, w_start, suppress_cull);
					BeginStream(hGeom, w_offset, w_verts, w_start);
				}
				if (!write(first, count))
					break;
				first += count;
			}
		};

		// Persistent shader slots frequently remain empty. Do not lock and
		// unlock the dynamic vertex stream for a slot that has no work.
		if (!slot->static_items.empty())
		{
			BeginStream(hGeom, w_offset, w_verts, w_start);

			for (StaticWMVecIt w_it = slot->static_items.begin(); w_it != slot->static_items.end();)
			{
				static_wallmark* W = *w_it;
				if (RImplementation.ViewBase.testSphere_dirty(W->bounds.P, W->bounds.R))
				{
					if (g_bEnableStatGather)
						Device.Statistic->RenderDUMP_WMS_Count++;
					const float dst = Device.vCameraPosition.distance_to_sqr(W->bounds.P);
					const float ssa = W->bounds.R * W->bounds.R / dst;
					if (ssa >= ssaCLIP)
					{
						write_bounded(u32(W->verts.size()), FALSE, [&](u32 first, u32 count)
						{
							static_wm_render(W, w_verts, first, count);
							return true;
						});
					}
				}

				const float time_end = W->TimeEnd();
				if (time_end == -1.f)
				{
					++w_it;
					continue;
				}

				const float lifetime = (RDEVICE.fTimeGlobal - W->TimeStart()) / time_end;
				if (lifetime < 1.f)
				{
					++w_it;
				}
				else
				{
					static_wm_destroy(W);
					*w_it = slot->static_items.back();
					slot->static_items.pop_back();
				}
			}

			FlushStream(hGeom, slot->shader, w_offset, w_verts, w_start, FALSE);
		}

		if (!slot->skeleton_items.empty())
		{
			BeginStream(hGeom, w_offset, w_verts, w_start);

			u32 skin_offset = slot->skeleton_offset;
			for (auto w_it = slot->skeleton_items.cbegin();
				w_it != slot->skeleton_items.cend(); ++w_it)
			{
				const intrusive_ptr<CSkeletonWallmark>& W = *w_it;
				if (!W)
					continue;
				const bool skinned = u32(w_it - slot->skeleton_items.cbegin()) < slot->skeleton_prepared;

#ifdef DEBUG
				if (W->used_in_render != Device.dwFrame)
				{
					Log("W->used_in_render", W->used_in_render);
					Log("Device.dwFrame", Device.dwFrame);
					VERIFY(W->used_in_render == Device.dwFrame);
				}
#endif

				if (g_bEnableStatGather)
					Device.Statistic->RenderDUMP_WMD_Count++;
				const u32 vertex_count = W->VCount();
				if (skinned)
				{
					write_bounded(vertex_count, TRUE, [&](u32 first, u32 count)
					{
						CopyMemory(w_verts, skin_verts.data() + skin_offset + first, count * sizeof(FVF::LIT));
						w_verts += count;
						return true;
					});
					skin_offset += vertex_count;
					continue;
				}

				write_bounded(vertex_count, TRUE, [&](u32 first, u32 count)
				{
					FVF::LIT* const w_save = w_verts;
					try
					{
						mt_tasks::lane_time time(mt_tasks::wallmark_skin);
						W->Parent()->RenderWallmark(W, w_verts, first / 3, count / 3);
						return true;
					}
					catch (...)
					{
						Msg("! Failed to render dynamic wallmark");
						w_verts = w_save;
						return false;
					}
				});

#ifdef DEBUG
				W->used_in_render = u32(-1);
#endif
			}

			slot->skeleton_items.clear();
			slot->skeleton_prepared = 0;
			FlushStream(hGeom, slot->shader, w_offset, w_verts, w_start, TRUE);
		}
	}

	lock.Leave(); // Physics may add wallmarks in parallel with rendering

	// Level-wmarks
	RImplementation.r_dsgraph_render_wmarks();
	Device.Statistic->RenderDUMP_WM.End();

	// Projection
	Device.mView = mSavedView;
	Device.mProject._43 = _43;
	RCache.set_xform_view(Device.mView);
	RCache.set_xform_project(Device.mProject);
}
