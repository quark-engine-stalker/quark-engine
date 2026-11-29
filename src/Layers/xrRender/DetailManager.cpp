// DetailManager.cpp: implementation of the CDetailManager class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#pragma hdrstop

#include "DetailManager.h"
#include "cl_intersect.h"
#include "../../xrCDB/Frustum.h"
#include "../../xrCore/job_system.h"
#include <xmmintrin.h>

#ifdef _EDITOR
#	include "ESceneClassList.h"
#	include "Scene.h"
#	include "SceneObject.h"
#	include "igame_persistent.h"
#	include "environment.h"
#else
#	include "../../xrEngine/igame_persistent.h"
#	include "../../xrEngine/environment.h"
#endif

const float dbgOffset = 0.f;
const int dbgItems = 128;

namespace
{
IC u32 detail_hash(u32 value)
{
	value ^= value >> 16;
	value *= 0x7FEB352Du;
	value ^= value >> 15;
	value *= 0x846CA68Bu;
	value ^= value >> 16;
	return value;
}

IC u32 detail_slot_jitter(const void* slot, u32 frame, u32 minimum, u32 maximum)
{
	R_ASSERT(maximum > minimum);
	const uintptr_t value = reinterpret_cast<uintptr_t>(slot);
	const u32 seed = frame ^ u32(value) ^ u32(value >> 32);
	return minimum + detail_hash(seed) % (maximum - minimum);
}

IC bool advance_detail_alpha(CDetailManager::SlotItemVec& items, float alpha_step)
{
	CDetailManager::SlotItem* const* item = items.data();
	CDetailManager::SlotItem* const* const item_end = item + items.size();
	constexpr size_t prefetch_distance = 8;
	bool still_fading = false;
	for (; item != item_end; ++item)
	{
		if (static_cast<size_t>(item_end - item) > prefetch_distance)
			_mm_prefetch(reinterpret_cast<const char*>(item[prefetch_distance]) +
				offsetof(CDetailManager::SlotItem, alpha), _MM_HINT_T0);

		CDetailManager::SlotItem& instance = **item;
		VERIFY(instance.alpha_target != 0);
		if (instance.alpha < 1.f)
		{
			instance.alpha = _min(instance.alpha + alpha_step, 1.f);
			still_fading = still_fading || instance.alpha < 1.f;
		}
	}
	return still_fading;
}

// Number of complete sub-chunks (4b id, 4b size, data) inside a chunk container.
// Only walks the headers: nothing is opened or decompressed. Used for diagnostics.
IC u32 count_sub_chunks(IReader& container)
{
	u32 count = 0;
	container.seek(0);
	while (container.elapsed() >= 8)
	{
		container.r_u32();
		const u32 size = container.r_u32();
		if (size > static_cast<u32>(container.elapsed()))
			break;
		container.advance(static_cast<int>(size));
		++count;
	}
	return count;
}

constexpr u32 detail_expand_block_size = 4096;

struct detail_expand_context
{
	DetailSlot* destination;
	const DetailSlot_v3* source;
	u32 count;
	__declspec(align(64)) volatile LONG next;
};

void expand_detail_slots_job(void* raw_context)
{
	detail_expand_context& context = *static_cast<detail_expand_context*>(raw_context);
	for (;;)
	{
		const LONG start_value = InterlockedExchangeAdd(&context.next, static_cast<LONG>(detail_expand_block_size));
		if (start_value < 0 || static_cast<u32>(start_value) >= context.count)
			return;

		const u32 start = static_cast<u32>(start_value);
		const u32 end = _min(start + detail_expand_block_size, context.count);
		for (u32 index = start; index < end; ++index)
			expand_v3(context.destination[index], context.source[index]);
	}
}
}

//--------------------------------------------------- Decompression
static int magic4x4[4][4] =
{
	{0, 14, 3, 13},
	{11, 5, 8, 6},
	{12, 2, 15, 1},
	{7, 9, 4, 10}
};

void bwdithermap(int levels, int magic[16][16])
{
	/* Get size of each step */
	float N = 255.0f / (levels - 1);

	/*
	* Expand 4x4 dither pattern to 16x16.  4x4 leaves obvious patterning,
	* and doesn't give us full intensity range (only 17 sublevels).
	*
	* magicfact is (N - 1)/16 so that we get numbers in the matrix from 0 to
	* N - 1: mod N gives numbers in 0 to N - 1, don't ever want all
	* pixels incremented to the next level (this is reserved for the
	* pixel value with mod N == 0 at the next level).
	*/

	float magicfact = (N - 1) / 16;
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++)
			for (int k = 0; k < 4; k++)
				for (int l = 0; l < 4; l++)
					magic[4 * k + i][4 * l + j] =
						(int)(0.5 + magic4x4[i][j] * magicfact +
							(magic4x4[k][l] / 16.) * magicfact);
}

//--------------------------------------------------- Decompression

void CDetailManager::SSwingValue::lerp(const SSwingValue& A, const SSwingValue& B, float f)
{
	float fi = 1.f - f;
	amp1 = fi * A.amp1 + f * B.amp1;
	amp2 = fi * A.amp2 + f * B.amp2;
	rot1 = fi * A.rot1 + f * B.rot1;
	rot2 = fi * A.rot2 + f * B.rot2;
	speed = fi * A.speed + f * B.speed;
}

//---------------------------------------------------

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

CDetailManager::CDetailManager()
{
	dtFS = 0;
	dtSlots = 0;
	soft_Geom = 0;
	hw_Geom = 0;
	hw_BatchSize = 0;
	hw_VB = 0;
	hw_IB = 0;
	m_time_rot_1 = 0;
	m_time_rot_2 = 0;
	m_time_pos = 0;
	m_global_time_old = 0;
	m_frame_calc = -1;
	m_frame_rendered = -1;

#ifdef DETAIL_RADIUS
	// KD: variable detail radius
	dm_size = dm_current_size;
	dm_cache_line = dm_current_cache_line;
	dm_cache1_line = dm_current_cache1_line;
	dm_cache_size = dm_current_cache_size;
	dm_fade = dm_current_fade;
	ps_r__Detail_density = ps_current_detail_density;
	ps_r__Detail_height = ps_current_detail_height;
	cache_level1 = (CacheSlot1**)Memory.mem_alloc(dm_cache1_line * sizeof(CacheSlot1*)
#ifdef USE_MEMORY_MONITOR
        , "CDetailManager::cache_level1"
#endif
	);
	for (u32 i = 0; i < dm_cache1_line; ++i)
	{
		cache_level1[i] = (CacheSlot1*)Memory.mem_alloc(dm_cache1_line * sizeof(CacheSlot1)
#ifdef USE_MEMORY_MONITOR
            , "CDetailManager::cache_level1 " + i
#endif
		);
		for (u32 j = 0; j < dm_cache1_line; ++j)
			new(&(cache_level1[i][j])) CacheSlot1();
	}

	cache = (Slot***)Memory.mem_alloc(dm_cache_line * sizeof(Slot**)
#ifdef USE_MEMORY_MONITOR
        , "CDetailManager::cache"
#endif
	);
	for (u32 i = 0; i < dm_cache_line; ++i)
		cache[i] = (Slot**)Memory.mem_alloc(dm_cache_line * sizeof(Slot*)
#ifdef USE_MEMORY_MONITOR
        , "CDetailManager::cache " + i
#endif
		);

	cache_pool = (Slot *)Memory.mem_alloc(dm_cache_size * sizeof(Slot)
#ifdef USE_MEMORY_MONITOR
        , "CDetailManager::cache_pool"
#endif
	);
	for (u32 i = 0; i < dm_cache_size; ++i)
		new(&(cache_pool[i])) Slot();
	/*
	CacheSlot1 						cache_level1[dm_cache1_line][dm_cache1_line];
	Slot*							cache		[dm_cache_line][dm_cache_line];	// grid-cache itself
	Slot							cache_pool	[dm_cache_size];				// just memory for slots */
#endif
}

CDetailManager::~CDetailManager()
{
	// CRender::OnFrame queues MT_CALC for this object at the start of the frame. A device reset later in the same
	// frame (vid_restart with changed grass settings) deletes the manager before that queue runs.
	RDEVICE.remove_from_seq_parallel_independent(fastdelegate::FastDelegate0<>(this, &CDetailManager::MT_CALC));
	stop_main_pack();
	if (dtFS)
	{
		FS.r_close(dtFS);
		dtFS = 0;
	}
#ifdef DETAIL_RADIUS
	for (u32 i = 0; i < dm_cache_size; ++i)
		cache_pool[i].~Slot();
	Memory.mem_free(cache_pool);

	for (u32 i = 0; i < dm_cache_line; ++i)
		Memory.mem_free(cache[i]);
	Memory.mem_free(cache);

	for (u32 i = 0; i < dm_cache1_line; ++i)
	{
		for (u32 j = 0; j < dm_cache1_line; ++j)
			cache_level1[i][j].~CacheSlot1();
		Memory.mem_free(cache_level1[i]);
	}
	Memory.mem_free(cache_level1);
#endif
}

/*
*/
#ifndef _EDITOR

/*
void dump	(CDetailManager::vis_list& lst)
{
	for (int i=0; i<lst.size(); i++)
	{
		Msg("%8x / %8x / %8x",	lst[i]._M_start, lst[i]._M_finish, lst[i]._M_end_of_storage._M_data);
	}
}
*/
void CDetailManager::Load()
{
	// Open directly; FS.r_open() already performs the VFS lookup.
	dtFS = FS.r_open("$level$", "level.details");
	if (!dtFS)
		return;

	// Header
	dtFS->r_chunk_safe(0, &dtH, sizeof(dtH));
	R_ASSERT(dtH.version == DETAIL_VERSION_3 || dtH.version == DETAIL_VERSION_4);
	u32 m_count = dtH.object_count;
	R_ASSERT(m_count <= (u32)dm_max_objects);

	// Models. Sub-chunk <i> of chunk 1 is model <i>, and exactly header.object_count
	// models are used: slot ids index straight into 'objects'. Address the sub-chunks
	// by ID, as the original loader did, instead of walking every sub-chunk that
	// happens to be present. A level.details may carry more sub-chunks than
	// object_count (spare/trailing/legacy models); that is harmless for rendering,
	// but a plain walk loaded all of them and then failed the strict size check,
	// which made such levels impossible to load (assertion at this line).
	// find_chunk() keeps a "next chunk" hint, so sequential ID lookups stay O(1).
	objects.reserve(m_count);
	IReader* m_fs = dtFS->open_chunk(1);
	R_ASSERT(m_fs);
	for (u32 m_id = 0; m_id < m_count; ++m_id)
	{
		IReader* model_reader = m_fs->open_chunk(m_id);
		if (!model_reader)
			Msg("! CDetailManager::Load: level.details has no model chunk %u (header object_count = %u)", m_id, m_count);
		R_ASSERT2(model_reader, "level.details: model chunk is missing (header object_count is larger than the number of model chunks)");

		CDetail* detail = xr_new<CDetail>();
		detail->Load(model_reader);
		objects.push_back(detail);
		model_reader->close();
	}
	const u32 model_chunk_count = count_sub_chunks(*m_fs);
	if (model_chunk_count != m_count)
		Msg("! CDetailManager::Load: level.details has %u model chunks, header object_count = %u (only chunk ids 0..%u are used)",
			model_chunk_count, m_count, m_count ? m_count - 1 : 0);
	m_fs->close();

	// Slots: copy into a heap-owned wide (v4) array, expanding v3 slots on the fly.
	u32 slot_count = dtH.size_x * dtH.size_z;
	dtSlots = xr_alloc_uninitialized<DetailSlot>(slot_count);
	IReader* m_slots = dtFS->open_chunk(2);
	R_ASSERT(m_slots);
	if (dtH.version == DETAIL_VERSION_4)
	{
		R_ASSERT(m_slots->length() >= slot_count * sizeof(DetailSlot));
		memcpy(dtSlots, m_slots->pointer(), slot_count * sizeof(DetailSlot));
	}
	else // DETAIL_VERSION_3: 16-byte slots -> expand into 20-byte working slots
	{
		R_ASSERT(m_slots->length() >= slot_count * sizeof(DetailSlot_v3));
		const DetailSlot_v3* source = static_cast<const DetailSlot_v3*>(m_slots->pointer());

		detail_expand_context context{dtSlots, source, slot_count, 0};
		const u32 block_count = (slot_count + detail_expand_block_size - 1) / detail_expand_block_size;
		const bool parallel_expand = block_count > 1 && xr_jobs::worker_count() > 0 &&
			!(Core.Params && strstr(Core.Params, "-no_mt_detail_load"));
		const u32 lane_count = parallel_expand ?
			_min(block_count, xr_jobs::available_thread_count()) : 1;

		xr_jobs::task_group group;
		xr_jobs::submit_many(&expand_detail_slots_job, &context,
			lane_count - 1, &group, xr_jobs::priority::normal);

		expand_detail_slots_job(&context);
		if (lane_count > 1)
			xr_jobs::wait(group);
	}
	m_slots->close();

	// Initialize 'vis' and 'cache'
	for (u32 i = 0; i < 3; ++i) m_visibles[i].resize(objects.size());
	cache_Initialize();

	// Make dither matrix
	bwdithermap(2, dither);

	// Hardware specific optimizations
	if (UseVS()) hw_Load();
	else soft_Load();

	// swing desc
	// normal
	swing_desc[0].amp1 = pSettings->r_float("details", "swing_normal_amp1");
	swing_desc[0].amp2 = pSettings->r_float("details", "swing_normal_amp2");
	swing_desc[0].rot1 = pSettings->r_float("details", "swing_normal_rot1");
	swing_desc[0].rot2 = pSettings->r_float("details", "swing_normal_rot2");
	swing_desc[0].speed = pSettings->r_float("details", "swing_normal_speed");
	// fast
	swing_desc[1].amp1 = pSettings->r_float("details", "swing_fast_amp1");
	swing_desc[1].amp2 = pSettings->r_float("details", "swing_fast_amp2");
	swing_desc[1].rot1 = pSettings->r_float("details", "swing_fast_rot1");
	swing_desc[1].rot2 = pSettings->r_float("details", "swing_fast_rot2");
	swing_desc[1].speed = pSettings->r_float("details", "swing_fast_speed");
}
#endif
void CDetailManager::Unload()
{
	stop_main_pack();
	ResetFrameState();
	if (UseVS()) hw_Unload();
	else soft_Unload();

	for (DetailIt it = objects.begin(); it != objects.end(); it++)
	{
		(*it)->Unload();
		xr_delete(*it);
	}
	objects.clear();
	m_visibles[0].clear();
	m_visibles[1].clear();
	m_visibles[2].clear();
	m_near.clear();
	m_near_runs.clear();
	m_near_fill.clear();
	m_main_pack.clear_and_free();
	m_main_pack_chunks = 0;
	m_main_pack_frame = u32(-1);
	FS.r_close(dtFS);
	dtFS = 0;
	xr_free(dtSlots); // heap-owned wide slot array (was a VFS alias pre-v4)
}

// One row of the level-1 cache, its slots in the order of the serial walk; every visible list entry goes to push.
// A slot belongs to one row only: rows may run on several threads at once.
template <typename Push>
void CDetailManager::UpdateVisibleRow(const VisibilityPass& pass, u32 _mz, Push& push)
{
	Fvector EYE = pass.eye;
	CFrustum View = pass.view;
	const float fade_limit = pass.fade_limit;
	const float fade_start = pass.fade_start;
	const float fade_range = pass.fade_range;
	const float r_ssaCHEAP = pass.ssa_cheap;
	const float lod_layers = pass.lod_layers;
	constexpr float lod_near_sq = 15.f * 15.f;
	constexpr float lod_blade_cover = .3f;
	const bool no_scale = pass.no_scale;
	const float alpha_step = pass.alpha_step;
	{
		for (u32 _mx = 0; _mx < dm_cache1_line; _mx++)
		{
			CacheSlot1& MS = cache_level1[_mz][_mx];
			if (MS.empty)
			{
				continue;
			}
			u32 mask = 0xff;
			u32 res = View.testSphere(MS.vis.sphere.P, MS.vis.sphere.R, mask);
			if (fcvNone == res)
			{
				continue; // invisible-view frustum
			}
			// test slots

			u32 dwCC = dm_cache1_count * dm_cache1_count;

			for (u32 _i = 0; _i < dwCC; _i++)
			{
				Slot* PS = *MS.slots[_i];
				Slot& S = *PS;

				// if slot empty - continue
				if (S.empty)
				{
					continue;
				}

				// if upper test = fcvPartial - test inner slots
				if (fcvPartial == res)
				{
					u32 _mask = mask;
					u32 _res = View.testSphere(S.vis.sphere.P, S.vis.sphere.R, _mask);
					if (fcvNone == _res)
					{
						continue; // invisible-view frustum
					}
				}
#ifndef _EDITOR
				if (!RImplementation.HOM.visible(S.vis))
				{
					continue; // invisible-occlusion
				}
#endif
				// Add to visibility structures
				bool upload_changed = false;
				if (RDEVICE.dwFrame > S.frame || pass.refresh_all)
				{
					// Calc fade factor	(per slot)
					float dist_sq = EYE.distance_to_sqr(S.vis.sphere.P);
					if (dist_sq > fade_limit)
					{
						S.hidden = true;
						continue;
					}
					float alpha = (dist_sq < fade_start) ? 0.f : (dist_sq - fade_start) / fade_range;
					float alpha_i = 1.f - alpha;
					float dist_sq_rcp = 1.f / dist_sq;
					const float visibility_scale = no_scale ? 1.f : alpha_i;
					// Decompressed item data/model bounds are immutable until cache_Task,
					// which resets frame to zero. Identical classification inputs preserve
					// the exact item order without rebuilding lists or repacking rows.
					const bool reuse_visible_lists =
#ifndef _EDITOR
						S.frame != 0 && !S.hidden &&
						S.grass_visibility_parameters_generation == m_grass_visibility_parameters_generation &&
						memcmp(&S.distance, &dist_sq, sizeof(float)) == 0 &&
						memcmp(&S.visibility_scale, &visibility_scale, sizeof(float)) == 0;
#else
						false; // Editor tools may mutate model bounds without cache_Task.
#endif
					S.distance = dist_sq;
					S.visibility_scale = visibility_scale;

					S.frame = RDEVICE.dwFrame + detail_slot_jitter(&S, RDEVICE.dwFrame, 15, 30);
					if (!reuse_visible_lists)
					{
						upload_changed = true;
						// Hidden grass. A low view ray crosses the grass layer over a path of its height / sin(angle to the
						// ground) and meets density * clump width * path * blade cover clumps on it: hundreds in a dense field,
						// while some dozens already cover the pixel. Only the share that leaves lod_layers of them on the ray
						// is drawn (a fixed choice per instance), so the screen keeps the same cover; near the camera (big
						// clumps, few layers) everything stays.
						float keep_share = 1.f;
						if (lod_layers > 0.f && dist_sq > lod_near_sq)
						{
							float cover = 0.f; // sum of r^2 of the slot's clumps, as drawn
							Fvector ground = {0.f, 0.f, 0.f};
							for (int sp_id = 0; sp_id < dm_obj_in_slot; sp_id++)
							{
								const SlotPart& sp = S.G[sp_id];
								if (sp.id == DetailSlot::ID_Empty) continue;
								const float R = objects[sp.id]->bv_sphere.R * S.visibility_scale;
								for (const SlotItem& Item : sp.items)
								{
									cover += Item.scale * Item.scale * R * R;
									ground.add(Item.normal);
								}
							}
							Fvector view;
							view.sub(S.vis.sphere.P, EYE);
							const float sin_view = _abs(view.dotproduct(ground)) / _max(view.magnitude() * ground.magnitude(), 1e-6f);
							// 4 r^2 (width * height) over the slot area of 4 m^2, a share of a clump's square covered by blades
							const float layers = cover * lod_blade_cover / _max(sin_view, .01f);
							if (layers > lod_layers)
								keep_share = lod_layers / layers;
						}
						for (int sp_id = 0; sp_id < dm_obj_in_slot; sp_id++)
						{
							SlotPart& sp = S.G[sp_id];
							if (sp.id == DetailSlot::ID_Empty) continue;

							sp.r_items[0].clear_not_free();
							sp.r_items[1].clear_not_free();
							sp.r_items[2].clear_not_free();
							sp.alpha_fading_mask = 0;

							float R = objects[sp.id]->bv_sphere.R;
							float Rq_drcp = R * R * dist_sq_rcp; // reordered expression for 'ssa' calc

							for (u32 item_index = 0; item_index < sp.items.size(); ++item_index)
							{
								SlotItem& Item = sp.items[item_index];
								float scale = Item.scale * S.visibility_scale;
								float ssa = no_scale ? scale : scale * scale * Rq_drcp;
								if (ssa < pass.ssa_min)
								{
									Item.alpha_target = 0;
									continue;
								}
								float item_keep_share = keep_share;
								if (ssa < pass.ssa_soft_min)
									item_keep_share *= sqrtf(ssa / pass.ssa_soft_min);
								if (item_keep_share < 1.f && detail_lod_hash(S.sx, S.sz, sp_id, item_index) >= item_keep_share)
								{
									Item.alpha_target = 0;
									continue;
								}
								u32 vis_id = 0;
								if (ssa > r_ssaCHEAP) vis_id = Item.vis_ID;

								sp.r_items[vis_id].push_back(&Item);

								if (S.hidden)
								{
									Item.alpha = 0;
									S.hidden = false;
								}
								Item.alpha_target = 1;
								if (Item.alpha < 1.f)
									sp.alpha_fading_mask |= static_cast<u8>(1u << vis_id);
								//2							visible[vis_id][sp.id].push_back(&Item);
							}
						}
						S.grass_visibility_parameters_generation = m_grass_visibility_parameters_generation;
					}
				}
				for (int sp_id = 0; sp_id < dm_obj_in_slot; sp_id++)
				{
					SlotPart& sp = S.G[sp_id];
					if (sp.id == DetailSlot::ID_Empty) continue;
					if (!sp.r_items[0].empty())
					{
						if (sp.alpha_fading_mask & 1u)
						{
							upload_changed = true;
							if (!advance_detail_alpha(sp.r_items[0], alpha_step))
								sp.alpha_fading_mask &= static_cast<u8>(~1u);
						}
						push(0, sp.id, VisibleSlotItems{&sp.r_items[0], &S});
					}
					if (!sp.r_items[1].empty())
					{
						if (sp.alpha_fading_mask & 2u)
						{
							upload_changed = true;
							if (!advance_detail_alpha(sp.r_items[1], alpha_step))
								sp.alpha_fading_mask &= static_cast<u8>(~2u);
						}
						push(1, sp.id, VisibleSlotItems{&sp.r_items[1], &S});
					}
					if (!sp.r_items[2].empty())
					{
						if (sp.alpha_fading_mask & 4u)
						{
							upload_changed = true;
							if (!advance_detail_alpha(sp.r_items[2], alpha_step))
								sp.alpha_fading_mask &= static_cast<u8>(~4u);
						}
						push(2, sp.id, VisibleSlotItems{&sp.r_items[2], &S});
					}
				}
				// Includes the final alpha step before the packed path becomes eligible.
				if (upload_changed)
					++S.grass_upload_source_generation;
			}
		}
	}
}

void CDetailManager::VisibleRowsLane(void* data)
{
	VisibleRowsWork& work = *static_cast<VisibleRowsWork*>(data);
	CDetailManager& self = *work.self;
	for (;;)
	{
		const u32 row = static_cast<u32>(InterlockedIncrement(&work.next_row) - 1);
		if (row >= self.m_visible_rows.size())
			break;
		xr_vector<VisibleEntry>& entries = self.m_visible_rows[row];
		entries.clear_not_free();
		auto push = [&entries](u32 variant, u32 object, const VisibleSlotItems& item)
		{
			entries.push_back({item, variant, object});
		};
		self.UpdateVisibleRow(*work.pass, row, push);
	}
}

void CDetailManager::VisibleRowsHelper(void* data)
{
	mt_tasks::lane_time time(mt_tasks::occlusion_grass);
	VisibleRowsLane(data);
}

// Squared slot distances, like Slot::distance
const float CDetailManager::far_band_edges[far_bands + 1] = {near_distance * near_distance, 5.6f * 5.6f, 7.84f * 7.84f,
	10.98f * 10.98f, 15.37f * 15.37f, 21.51f * 21.51f, 30.12f * 30.12f, flt_max};

// The entries of a visible list (sorted from near to far) in a far band, or all of them
void CDetailManager::band_range(const xr_vector<VisibleSlotItems>& vis, u32 band, u32& begin, u32& end) const
{
	begin = 0;
	end = static_cast<u32>(vis.size());
	if (band == all_bands)
		return;
	VERIFY(band >= near_bands && band < all_bands);
	auto nearer = [](const VisibleSlotItems& visible, float distance) { return visible.slot->distance < distance; };
	const float* const edge = far_band_edges + (band - near_bands);
	begin = static_cast<u32>(std::lower_bound(vis.begin(), vis.end(), edge[0], nearer) - vis.begin());
	end = static_cast<u32>(std::lower_bound(vis.begin() + begin, vis.end(), edge[1], nearer) - vis.begin());
}

// The wave instances of the near slots in runs of one band, variant and model, each run from near to far
void CDetailManager::sort_near_instances(const Fvector& eye)
{
	PROF_EVENT();
	// Band b ends at the distance ((b + 1) / 2)^2: squared, ((b + 1) / 2)^4
	static const float band_ends[near_bands - 1] = {.0625f, 1.f, 5.0625f, 16.f};
	const u32 object_count = static_cast<u32>(objects.size());
	const u32 runs = near_bands * 3 * object_count;
	// Counted, then placed: every instance is visited twice, nothing is moved but the final entries
	auto walk = [&](auto&& visit)
	{
		for (u32 variant = 1; variant < 3; ++variant)
			for (u32 object = 0; object < object_count; ++object)
				for (const VisibleSlotItems& visible : m_visibles[variant][object])
				{
					if (visible.slot->distance >= far_band_edges[0])
						break;
					for (const SlotItem* item : *visible.items)
					{
						const float dx = item->xform[0].w - eye.x, dy = item->xform[1].w - eye.y, dz = item->xform[2].w - eye.z;
						const float distance_sq = dx * dx + dy * dy + dz * dz;
						u32 band = 0;
						for (const float end : band_ends)
							band += distance_sq >= end;
						visit((band * 3 + variant) * object_count + object, NearInstance{distance_sq, visible.slot, item});
					}
				}
	};
	m_near_runs.assign(runs + 1, 0);
	walk([this](u32 run, const NearInstance&) { ++m_near_runs[run + 1]; });
	for (u32 run = 0; run < runs; ++run)
		m_near_runs[run + 1] += m_near_runs[run];
	m_near.resize(m_near_runs[runs]);
	m_near_fill.assign(m_near_runs.begin(), m_near_runs.end() - 1);
	walk([this](u32 run, const NearInstance& instance) { m_near[m_near_fill[run]++] = instance; });
	for (u32 run = 0; run < runs; ++run)
		std::sort(m_near.begin() + m_near_runs[run], m_near.begin() + m_near_runs[run + 1],
			[](const NearInstance& a, const NearInstance& b)
			{ return a.distance_sq != b.distance_sq ? a.distance_sq < b.distance_sq : a.item < b.item; });
}

void CDetailManager::UpdateVisibleM()
{
	VisibilityPass pass;
	pass.eye = RDEVICE.vCameraPosition_saved;
	pass.view.CreateFromMatrix(RDEVICE.mFullTransform_saved, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);
	pass.fade_limit = dm_fade * dm_fade;
	pass.fade_start = 1.f;
	pass.fade_range = pass.fade_limit - pass.fade_start;
	// Use this frame's camera. MT_CALC can run before or alongside CRender::Calculate.
	pass.ssa_min = _sqr(ps_r__ssaDISCARD) / r_ssa_screen_factor(RDEVICE.dwWidth, RDEVICE.dwHeight, RDEVICE.fFOV);
	pass.ssa_cheap = 16 * pass.ssa_min;
	pass.no_scale = psDeviceFlags2.test(rsNoScale);
	pass.ssa_soft_min = pass.ssa_min;
	if (!pass.no_scale && ps_r__detail_min_size > 0.f && ps_r__detail_min_size <= 16.f)
	{
		const float focal = .5f * float(RDEVICE.dwHeight) / tanf(deg2rad(RDEVICE.fFOV * .5f));
		const float focal_step = focal > 1.f ? exp2f(ceilf(log2f(focal) * 2.f) * .5f) : 0.f;
		if (focal_step > 0.f)
			pass.ssa_soft_min = _max(pass.ssa_min, _sqr(ps_r__detail_min_size / focal_step));
	}
	VERIFY(pass.ssa_soft_min >= pass.ssa_min);
	pass.lod_layers = ps_r__detail_lod;
	pass.alpha_step = RDEVICE.fTimeDelta;
	pass.refresh_all = pass.ssa_min < m_grass_visibility_ssa_min ||
		pass.ssa_soft_min < m_grass_visibility_ssa_soft_min;
	const u32 fp_control = _mm_getcsr() & ~0x3fu;
	if (memcmp(&m_grass_visibility_ssa_min, &pass.ssa_min, sizeof(float)) != 0 ||
		memcmp(&m_grass_visibility_ssa_soft_min, &pass.ssa_soft_min, sizeof(float)) != 0 ||
		memcmp(&m_grass_visibility_lod, &ps_r__detail_lod, sizeof(float)) != 0 ||
		m_grass_visibility_no_scale != pass.no_scale || m_grass_visibility_fp_control != fp_control)
	{
		++m_grass_visibility_parameters_generation;
		m_grass_visibility_ssa_min = pass.ssa_min;
		m_grass_visibility_ssa_soft_min = pass.ssa_soft_min;
		m_grass_visibility_lod = ps_r__detail_lod;
		m_grass_visibility_no_scale = pass.no_scale;
		m_grass_visibility_fp_control = fp_control;
	}

	RDEVICE.Statistic->RenderDUMP_DT_VIS.Begin();
	const u32 rows = dm_cache1_line;
	// A small grass radius has a few rows and little work: one thread; r2_mt off keeps it all on the main thread
	const u32 lanes = rows >= 16 && ps_r2_ls_flags.test(R2FLAG_EXP_MT_CALC) ?
		_min(4u, xr_jobs::worker_count()) : 1;
	if (lanes < 2)
	{
		auto push = [this](u32 variant, u32 object, const VisibleSlotItems& item)
		{
			m_visibles[variant][object].push_back(item);
		};
		for (u32 row = 0; row < rows; ++row)
			UpdateVisibleRow(pass, row, push);
	}
	else
	{
		// The rows go to whichever lane is free and keep what they add; the lists are then filled in row order, as the
		// serial walk fills them (the render's batches and upload keys follow that order). The camera moving rebuilds
		// the lists of every slot it re-evaluates: one thread made the render wait for it.
		m_visible_rows.resize(rows);
		VisibleRowsWork work = {this, &pass, 0};
		xr_jobs::task_group group;
		xr_jobs::submit_many(&VisibleRowsHelper, &work, lanes - 1, &group, xr_jobs::priority::high);
		VisibleRowsLane(&work);
		xr_jobs::wait_own(group);
		mt_tasks::lanes(mt_tasks::occlusion_grass, lanes);
		for (const xr_vector<VisibleEntry>& entries : m_visible_rows)
			for (const VisibleEntry& entry : entries)
				m_visibles[entry.variant][entry.object].push_back(entry.item);
	}
	// Near slots first: an alpha-tested blade cannot write depth before its pixel shader, but the grass already drawn
	// still rejects the farther grass behind it. Distance ties keep one fixed order.
	auto nearer = [](const VisibleSlotItems& a, const VisibleSlotItems& b)
	{
		return a.slot->distance != b.slot->distance ? a.slot->distance < b.slot->distance : a.items < b.items;
	};
	m_grass_tile_shift = UseVS() ? grass_tile_shift : 0;
	for (u32 variant = 0; variant < 3; ++variant)
		for (xr_vector<VisibleSlotItems>& vis : m_visibles[variant])
		{
			if (variant || !m_grass_tile_shift)
				std::sort(vis.begin(), vis.end(), nearer);
			if (!m_grass_tile_shift)
				continue;
			// Variant 0 and the last band of the others go tile by tile (the pass switches the tile predicate between
			// them), nearer tiles first. The band edges still split the lists: the tail past the last edge is reordered.
			const auto first = variant ? std::lower_bound(vis.begin(), vis.end(), far_band_edges[far_bands - 1],
				[](const VisibleSlotItems& visible, float distance) { return visible.slot->distance < distance; }) : vis.begin();
			const int eye_x = iFloor(pass.eye.x / dm_slot_size + .5f) >> m_grass_tile_shift;
			const int eye_z = iFloor(pass.eye.z / dm_slot_size + .5f) >> m_grass_tile_shift;
			std::sort(first, vis.end(), [&](const VisibleSlotItems& a, const VisibleSlotItems& b)
			{
				const int ax = (a.slot->sx >> m_grass_tile_shift) - eye_x, az = (a.slot->sz >> m_grass_tile_shift) - eye_z;
				const int bx = (b.slot->sx >> m_grass_tile_shift) - eye_x, bz = (b.slot->sz >> m_grass_tile_shift) - eye_z;
				const int ad = ax * ax + az * az, bd = bx * bx + bz * bz;
				if (ad != bd)
					return ad < bd;
				const u32 ak = grass_tile_key(*a.slot), bk = grass_tile_key(*b.slot);
				return ak != bk ? ak < bk : nearer(a, b);
			});
		}
	build_grass_tiles();
	if (UseVS())
		sort_near_instances(pass.eye);
	RDEVICE.Statistic->RenderDUMP_DT_VIS.End();
}

// The tiles of variant 0 in the order its lists visit them, each with the box of its slots
void CDetailManager::build_grass_tiles()
{
	m_grass_tiles.clear_not_free();
	m_grass_tile_map.clear();
	if (!m_grass_tile_shift)
		return;
	for (u32 variant = 0; variant < 3; ++variant)
	for (u32 object = 0; object < m_visibles[variant].size() && object < objects.size(); ++object)
	{
		const xr_vector<VisibleSlotItems>& vis = m_visibles[variant][object];
		const u32 model_indices = objects[object]->number_indices;
		u32 last_key = 0, last_tile = u32(-1); // every key value is a tile: (-1, -1) is 0xffffffff
		u32 begin = 0, end = static_cast<u32>(vis.size());
		if (variant)
			band_range(vis, all_bands - 1, begin, end);
		for (u32 i = begin; i < end; ++i)
		{
			const VisibleSlotItems& visible = vis[i];
			const u32 key = grass_tile_key(*visible.slot);
			if (key != last_key || last_tile == u32(-1))
			{
				last_key = key;
				const auto it = m_grass_tile_map.find(key);
				if (it != m_grass_tile_map.end())
					last_tile = it->second;
				else
				{
					last_tile = static_cast<u32>(m_grass_tiles.size());
					m_grass_tile_map.emplace(key, last_tile);
					GrassTile tile;
					tile.key = key;
					tile.box.invalidate();
					tile.indices = 0;
					tile.predicate = nullptr;
					m_grass_tiles.push_back(tile);
				}
			}
			m_grass_tiles[last_tile].box.merge(visible.slot->vis.box);
			m_grass_tiles[last_tile].indices += static_cast<u32>(visible.items->size()) * model_indices;
		}
	}
}

void CDetailManager::prepare_frame_state()
{
	const u32 current_frame = RDEVICE.dwFrame;
	if (m_frame_state.frame == current_frame)
	{
		return;
	}

#ifndef _EDITOR
	const float factor = g_pGamePersistent->Environment().wind_strength_factor;
#else
	const float factor = 0.3f;
#endif
	swing_current.lerp(swing_desc[0], swing_desc[1], factor);

	float fDelta = Device.fTimeGlobal - m_global_time_old;
	if ((fDelta < 0) || (fDelta > 1))
		fDelta = 0.03f;
	m_global_time_old = Device.fTimeGlobal;

	m_time_rot_1 += (PI_MUL_2 * fDelta / swing_current.rot1);
	m_time_rot_2 += (PI_MUL_2 * fDelta / swing_current.rot2);
	m_time_pos += fDelta * swing_current.speed;

	const float tm_rot1 = m_time_rot_1;
	const float tm_rot2 = m_time_rot_2;
	Fvector4 dir1;
	Fvector4 dir2;
	dir1.set(_sin(tm_rot1), 0, _cos(tm_rot1), 0).normalize().mul(swing_current.amp1);
	dir2.set(_sin(tm_rot2), 0, _cos(tm_rot2), 0).normalize().mul(swing_current.amp2);

	const float scale = 1.f / 16384.f;
	m_frame_state.animated_consts.set(scale, scale, ps_r__Detail_l_aniso, ps_r__Detail_l_ambient);
	m_frame_state.still_consts.set(scale, scale, scale, 1.f);
	m_frame_state.wave[0].set(1.f / 5.f, 1.f / 7.f, 1.f / 3.f, m_time_pos);
	m_frame_state.wave[1].set(1.f / 3.f, 1.f / 7.f, 1.f / 5.f, m_time_pos);
	m_frame_state.previous_wave[0].set(1.f / 5.f, 1.f / 7.f, 1.f / 3.f, m_previous_time);
	m_frame_state.previous_wave[1].set(1.f / 3.f, 1.f / 7.f, 1.f / 5.f, m_previous_time);
	m_frame_state.wave[0].div(PI_MUL_2);
	m_frame_state.wave[1].div(PI_MUL_2);
	m_frame_state.previous_wave[0].div(PI_MUL_2);
	m_frame_state.previous_wave[1].div(PI_MUL_2);
	m_frame_state.wind[0].set(dir1);
	m_frame_state.wind[1].set(dir2);
	m_frame_state.previous_wind[0].set(m_previous_dir1);
	m_frame_state.previous_wind[1].set(m_previous_dir2);

	m_frame_state.bender_count = 0;
	m_frame_state.current_benders = 0;
	m_frame_state.previous_benders = 0;
	if (g_pGamePersistent)
	{
		g_pGamePersistent->PrepareGrassFrameState();
		const IGame_Persistent::grass_data& grass_data = g_pGamePersistent->grass_shader_data;
		m_frame_state.bender_count = grass_data.render_bender_count;
		if (m_frame_state.bender_count)
		{
			m_frame_state.current_benders = grass_data.render_benders;
			m_frame_state.previous_benders = grass_data.render_previous_benders;
		}
	}

	m_previous_time = m_time_pos;
	m_previous_dir1.set(dir1);
	m_previous_dir2.set(dir2);
	m_frame_state.frame = current_frame;

}

void CDetailManager::prepare_spot_candidates()
{
	u32 generation = ++m_grass_spot_candidate_generation;
	if (!generation)
	{
		for (u32 z = 0; z < dm_cache_line; ++z)
			for (u32 x = 0; x < dm_cache_line; ++x)
				cache[z][x]->grass_spot_candidate_generation = 0;
		generation = ++m_grass_spot_candidate_generation;
	}

	// The existing light fade becomes zero at sqrt(200) XZ units. Add two
	// cells so the grid broad phase remains conservative; the original exact
	// slot fade test still decides whether anything is rendered.
	const float influence_radius = 14.14213562f + dm_slot_size * 2.f;
	const int min_sx = iFloor((light_position.x - influence_radius) / dm_slot_size);
	const int max_sx = iFloor((light_position.x + influence_radius) / dm_slot_size);
	const int min_sz = iFloor((light_position.z - influence_radius) / dm_slot_size);
	const int max_sz = iFloor((light_position.z + influence_radius) / dm_slot_size);

	for (int sx = min_sx; sx <= max_sx; ++sx)
	{
		const int gx = w2cg_X(sx);
		if (gx < 0 || gx >= int(dm_cache_line))
			continue;
		for (int sz = min_sz; sz <= max_sz; ++sz)
		{
			const int gz = w2cg_Z(sz);
			if (gz < 0 || gz >= int(dm_cache_line))
				continue;

			Slot* const slot = cache[gz][gx];
			if (!slot->empty && slot->type == stReady)
				slot->grass_spot_candidate_generation = generation;
		}
	}
}

void CDetailManager::PrepareSunShadowCascades(const CFrustum* const* frustums, u32 count, const Fvector& sun_direction)
{
	const u32 cascade_count = _min(count, grass_sun_cascade_capacity);
	m_grass_sun_cascade_count = cascade_count;
	m_grass_sun_cascade_index = u32(-1);
	m_grass_sun_direction.normalize_safe(sun_direction);

	for (u32 i = 0; i < grass_sun_cascade_capacity; ++i)
		m_grass_sun_cascade_frustums[i] = i < cascade_count ? frustums[i] : 0;

	// A new prepared sun volume means the old per-slot masks are stale. The slot
	// data itself is kept in the detail cache; a generation tag avoids touching
	// every cached slot here and computes each mask lazily only if that slot is
	// actually referenced by a visible detail list.
	++m_grass_sun_cascade_generation;
	if (m_grass_sun_cascade_generation == 0)
	{
		m_grass_sun_cascade_generation = 1;
		if (dtFS)
		{
			for (u32 z = 0; z < dm_cache_line; ++z)
				for (u32 x = 0; x < dm_cache_line; ++x)
					if (Slot* slot = cache[z][x])
						slot->grass_sun_cascade_generation = 0;
		}
	}

	// The slots of every cascade, listed once: a cascade pass walked every visible slot of every model and variant to
	// drop the ones outside it. The model-level OR still lets a pass skip the shader setup of a model with none.
	for (u32 variant = 0; variant < 3; ++variant)
	{
		xr_vector<u8>& object_masks = m_grass_sun_object_masks[variant];
		object_masks.assign(objects.size(), 0);
		for (u32 cascade = 0; cascade < cascade_count; ++cascade)
		{
			xr_vector<xr_vector<u32>>& lists = m_grass_sun_slots[cascade][variant];
			lists.resize(objects.size());
			for (xr_vector<u32>& list : lists)
				list.clear_not_free();
		}
		vis_list& visible = m_visibles[variant];
		const u32 model_count = _min(static_cast<u32>(visible.size()), static_cast<u32>(object_masks.size()));
		for (u32 object_index = 0; object_index < model_count; ++object_index)
		{
			u32 object_mask = 0;
			xr_vector<VisibleSlotItems>& slots = visible[object_index];
			xr_vector<GrassSunSlotOrder>& order = m_grass_sun_order;
			order.clear_not_free();
			for (u32 slot_index = 0; slot_index < slots.size(); ++slot_index)
			{
				const u32 mask = sun_shadow_mask_for_slot(*slots[slot_index].slot);
				object_mask |= mask;
				if (mask)
					order.push_back({slots[slot_index].slot->vis.sphere.P.dotproduct(m_grass_sun_direction),
						slot_index, mask});
			}
			object_masks[object_index] = static_cast<u8>(object_mask);
			// Cascades need the same sun-depth order: sort their union once, then filter it.
			std::sort(order.begin(), order.end(), [](const GrassSunSlotOrder& a, const GrassSunSlotOrder& b)
			{
				return a.depth != b.depth ? a.depth < b.depth : a.index < b.index;
			});
			for (const GrassSunSlotOrder& slot : order)
				for (u32 cascade = 0; cascade < cascade_count; ++cascade)
					if (slot.cascade_mask & (1u << cascade))
						m_grass_sun_slots[cascade][variant][object_index].push_back(slot.index);
		}
	}
}

void CDetailManager::SetSunShadowCascade(u32 cascade_index)
{
	m_grass_sun_cascade_index = cascade_index < m_grass_sun_cascade_count ? cascade_index : u32(-1);
}

void CDetailManager::ClearSunShadowCascades()
{
	m_grass_sun_cascade_count = 0;
	m_grass_sun_cascade_index = u32(-1);
	for (u32 i = 0; i < grass_sun_cascade_capacity; ++i)
		m_grass_sun_cascade_frustums[i] = 0;
}

u32 CDetailManager::sun_shadow_mask_for_slot(Slot& slot)
{
	if (!m_grass_sun_cascade_count)
		return 0xffffffffu;

	if (slot.grass_sun_cascade_generation == m_grass_sun_cascade_generation)
		return slot.grass_sun_cascade_mask;

	u32 mask = 0;
	for (u32 cascade = 0; cascade < m_grass_sun_cascade_count; ++cascade)
	{
		const CFrustum* const frustum = m_grass_sun_cascade_frustums[cascade];
		if (frustum && frustum->testSphere_dirty(slot.vis.sphere.P, slot.vis.sphere.R))
			mask |= 1u << cascade;
	}

	// Hidden grass of the shadow maps, as r__detail_lod for the view: a sun ray through a dense field crosses dozens of
	// clumps, while a few already shade its texel, so the passes keep the share of the instances (a fixed choice by
	// lod_rank) that leaves r__detail_sun_lod of them on the ray. In 1/256 steps: the packed rows follow the sun slowly.
	u32 keep = 65536;
	if (mask && ps_r__detail_sun_lod > 0.f && slot.grass_cover > 0.f)
	{
		const float ground = slot.grass_ground.magnitude();
		const float sin_sun = ground > 0.f ? _abs(slot.grass_ground.dotproduct(m_grass_sun_direction)) / ground : 1.f;
		const float layers = slot.grass_cover * _sqr(slot.visibility_scale) * .3f / _max(sin_sun, .05f);
		if (layers > ps_r__detail_sun_lod)
			keep = _min(65536u, (iCeil(65536.f * ps_r__detail_sun_lod / layers) + 255u) & ~255u);
	}
	slot.grass_sun_keep = keep;
	slot.grass_sun_cascade_mask = mask;
	slot.grass_sun_cascade_generation = m_grass_sun_cascade_generation;
	return mask;
}

void CDetailManager::Render()
{
	PROF_EVENT();
#ifndef _EDITOR
	if (0 == dtFS) return;
	if (!psDeviceFlags.is(rsDetails)) return;
#endif

	// MT
	MT_SYNC();

	RDEVICE.Statistic->RenderDUMP_DT_Render.Begin();
	g_pGamePersistent->m_pGShaderConstants->m_blender_mode.w = 1.0f; //--#SM+#-- Флaa нaчaлa ?aндa?a o?aвu [begin of grass render]
	prepare_frame_state();

	const bool spot_shadow_pass = fade_distance <= -1.f;

	if (UseVS() && spot_shadow_pass)
		prepare_spot_candidates();
	++m_grass_render_fade_generation;

	RCache.set_CullMode(CULL_NONE);
	RCache.set_xform_world(Fidentity);
	if (UseVS()) hw_Render();
	else soft_Render();
	RCache.set_CullMode(CULL_CCW);

	g_pGamePersistent->m_pGShaderConstants->m_blender_mode.w = 0.0f; //--#SM+#-- Флaa eонцa ?aндa?a o?aвu [end of grass render]	

	RDEVICE.Statistic->RenderDUMP_DT_Render.End();
	InterlockedExchange(&m_frame_rendered, static_cast<LONG>(RDEVICE.dwFrame));
}

void CDetailManager::ResetFrameState()
{
	m_frame_state.frame = u32(-1);
	m_main_pack_frame = u32(-1);
	m_detail_upload_frame = u32(-1);
	++m_detail_upload_generation;
	m_detail_upload_count = 0;
	m_detail_upload_build_count = 0;
	m_detail_upload_slots.clear_and_free();
	m_detail_upload_sources.clear();
	m_detail_upload_sources.rehash(0);
	m_detail_upload_last_reset_frame = RDEVICE.dwFrame;
	m_detail_upload_fp_control = 0;
	m_detail_upload_reset_pending = false;
	m_detail_upload_key_count = 0;
	m_detail_upload_keys.clear_and_free();
	for (auto& groups : m_detail_upload_groups)
		groups.clear_and_free();
	m_detail_upload_xforms.clear_and_free();
	m_detail_upload_extra.clear_and_free();
	m_grass_spot_candidate_generation = 0;
	ClearSunShadowCascades();
	// A level is allowed to have no level.details. In that case Load() returns
	// before cache_Initialize() and the cache entries have no valid Slot objects.
	// Keep the per-manager state reset, but only touch slots owned by a loaded
	// details database. The null check also makes a partial teardown idempotent.
	if (dtFS)
	{
		for (u32 z = 0; z < dm_cache_line; ++z)
			for (u32 x = 0; x < dm_cache_line; ++x)
				if (Slot* slot = cache[z][x])
					slot->grass_spot_candidate_generation = 0;
	}
}

void __stdcall CDetailManager::MT_CALC()
{
	if (!this || !MT.IsValid()) return; // DIIIRTY HACK !!!

#ifndef _EDITOR
	if (0 == RImplementation.Details) return; // possibly deleted
	if (0 == dtFS) return;
	if (!psDeviceFlags.is(rsDetails)) return;
#endif

	PROF_EVENT("CDetailManager::MT_CALC");
	// A device reset leaves the camera at the origin for a frame until the game moves it again: the grass cache jumped
	// there and back, two whole-cache decompressions per vid_restart
	if (RDEVICE.vCameraPosition_saved.x == 0.f && RDEVICE.vCameraPosition_saved.y == 0.f && RDEVICE.vCameraPosition_saved.z == 0.f)
		return;
	bool pack = false;
	MT.Enter();
	const u32 current_frame = RDEVICE.dwFrame;
	const u32 calculated_frame = static_cast<u32>(InterlockedCompareExchange(&m_frame_calc, 0, 0));
	if (calculated_frame != current_frame)
	{
		const u32 rendered_frame = static_cast<u32>(InterlockedCompareExchange(&m_frame_rendered, 0, 0));
		if ((rendered_frame + 1) == current_frame) //already rendered
		{
			mt_tasks::lane_time time(mt_tasks::occlusion_grass);
			stop_main_pack(); // a frame whose render drew no grass left its lanes going
			Fvector EYE = RDEVICE.vCameraPosition_saved;

			int s_x = iFloor(EYE.x / dm_slot_size + .5f);
			int s_z = iFloor(EYE.z / dm_slot_size + .5f);

			RDEVICE.Statistic->RenderDUMP_DT_Cache.Begin();
			cache_Update(s_x, s_z, EYE, dm_max_decompress);
			RDEVICE.Statistic->RenderDUMP_DT_Cache.End();

			UpdateVisibleM();
			// Packed only from a worker (the main thread would pay the packing and the copy), by lanes started after
			// the lock: the render goes on with the visible lists meanwhile
			pack = UseVS() && xr_jobs::is_worker_thread();
			if (pack)
			{
				// The chunks in the draw order of the main pass: the far bands of variants 1 and 2 model by model, then the
				// whole lists of variant 0 (the near instances are written by the pass itself)
				u32 chunks = 0;
				m_main_pack_first.resize((far_bands + 1) * 3 * objects.size());
				for (u32 band = near_bands; band <= all_bands; ++band)
					for (u32 variant = band < all_bands ? 1 : 0; variant < (band < all_bands ? 3u : 1u); ++variant)
						for (u32 object = 0; object < objects.size(); ++object)
						{
							m_main_pack_first[band_pack_index(band, variant, object)] = chunks;
							u32 first, last;
							band_range(m_visibles[variant][object], band, first, last);
							const xr_vector<VisibleSlotItems>& vis = m_visibles[variant][object];
							for (u32 begin = first, end; begin < last; begin = end, ++chunks)
							{
								end = _min(begin + main_pack_chunk, last);
								// A tiled chunk keeps to one tile: the pass switches the tile predicate between chunks
								if ((variant == 0 || band == all_bands - 1) && m_grass_tile_shift)
								{
									const u32 key = grass_tile_key(*vis[begin].slot);
									for (u32 i = begin + 1; i < end; ++i)
										if (grass_tile_key(*vis[i].slot) != key)
										{
											end = i;
											break;
										}
								}
								if (m_main_pack.size() <= chunks)
									m_main_pack.resize(chunks + 1);
								MainPassPack& chunk = m_main_pack[chunks];
								chunk.variant = variant;
								chunk.object = object;
								chunk.begin = begin;
								chunk.end = end;
							}
						}
				m_main_pack_chunks = chunks;
				m_main_pack_fp_control = _mm_getcsr() & ~0x3fu;
				m_main_pack_frame = current_frame;
				m_main_pack_next = static_cast<LONG>(chunks);
				m_main_pack_lane = 0;
				m_main_pack_claim = -1;
				// One lane while the pass copies nearly everything (packed or from its upload cache); more while it
				// still writes many instances itself (a moving camera): extra lanes take workers from the rest
				if (m_main_slow_instances > 32768)
					m_main_pack_lane_count = _min(m_main_pack_lane_count + 1, main_pack_lanes);
				else if (m_main_slow_instances < 8192 && m_main_pack_lane_count > 1)
					--m_main_pack_lane_count;
				m_main_slow_instances = 0;
			}
			InterlockedExchange(&m_frame_calc, static_cast<LONG>(current_frame));
		}
	}
	MT.Leave();
	if (pack)
	{
		const u32 lanes = _min(m_main_pack_lane_count, xr_jobs::worker_count());
		xr_jobs::submit_many(&pack_main_lane, this, lanes, &m_main_pack_group, xr_jobs::priority::high);
		mt_tasks::lanes(mt_tasks::occlusion_grass, lanes);
	}
}

// The lanes stop at their next model and are joined: they read the visible lists and slots that details_clear and
// the next MT_CALC change
void CDetailManager::stop_main_pack()
{
	InterlockedExchange(&m_main_pack_claim, MAXLONG);
	xr_jobs::wait_own(m_main_pack_group);
}

void CDetailManager::details_clear()
{
	stop_main_pack();

	// Disable fade, next render will be scene
	fade_distance = 99999;

	if (ps_ssfx_grass_shadows.x <= 0)
		return;

	for (u32 x = 0; x < 3; x++)
	{
		vis_list& list = m_visibles[x];

		for (u32 O = 0; O < objects.size(); O++)
		{
			CDetail& Object = *objects[O];
			xr_vector<VisibleSlotItems>& vis = list[O];
			if (!vis.empty())
			{
				vis.clear_not_free();
			}
		}
	}
}
