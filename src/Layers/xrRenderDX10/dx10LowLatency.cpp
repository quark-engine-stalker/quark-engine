#include "stdafx.h"
#pragma hdrstop

#include "dx10LowLatency.h"
#include "../xrRender/HW.h"
#include "../xrRender/xrRender_console.h"

#include <nvapi.h>
#include <d3d11_4.h>
#include <atomic>
#include <mutex>

namespace
{
enum { mode_off, mode_on, mode_reflex, mode_reflex_boost };

constexpr double present_block_target_us = 1000.0;
constexpr double wait_max_us = 30000.0;
constexpr UINT dxgi_default_queue = 3;

ID3D11Device* applied_device = nullptr;
u32 applied_mode = mode_off;
u32 applied_interval_us = 0;
bool queue_lowered = false;
bool reflex_active = false;
bool frame_open = false;
bool render_open = false;
NvU64 frame_id = 0;
double wait_us = 0.0;
u64 last_limited_start = 0;
u64 present_start = 0;

// The panel measures input to the end of rendering, with one fence marker before each Present.
constexpr u32 meter_slots = 64;
constexpr u32 meter_settle_frames = 30;
constexpr u32 mode_count = 4;

ID3D11Fence* meter_fence = nullptr;
ID3D11DeviceContext4* meter_context = nullptr;
bool meter_failed = false;
bool meter_requested = false;
bool meter_active = false;
u64 meter_frame_start = 0;
u64 meter_value = 0;
u64 meter_first_value = 0;
int meter_gpu_pending = -1;
HANDLE meter_work = nullptr;
HANDLE meter_events[meter_slots];
struct meter_view
{
	Fvector position;
	Fvector direction;
	float fov;

	bool matches(const meter_view& other) const
	{
		return position.distance_to_sqr(other.position) <= 0.25f && direction.dotproduct(other.direction) >= 0.996f &&
			fabsf(fov - other.fov) <= 0.5f;
	}
};

meter_view current_view()
{
	return {Device.vCameraPosition, Device.vCameraDirection, Device.fFOV};
}

struct meter_frame
{
	ID3D11Fence* fence;
	u64 start;
	u32 mode, generation, activation;
	int gpu_pending;
	meter_view view;
};
meter_frame meter_frames[meter_slots];

// Old modes in this generation can be compared after switching back to the same scene.
u32 generation = 0;
u32 activation = 0;
int generation_limit = -1;
bool generation_vsync = false;
std::atomic<long> meter_pending{0};
struct meter_result
{
	IRenderDeviceRender::latency_report::sample sample;
	u64 updated = 0;
	u32 generation = 0, activation = 0;
	meter_view view;
};
std::mutex meter_results_mutex;
meter_result meter_results[mode_count];

void restart_meter()
{
	++generation;
	meter_frame_start = 0;
	meter_first_value = meter_value;
	meter_gpu_pending = -1;
}

void reset_wait()
{
	wait_us = 0.0;
	last_limited_start = 0;
	if (applied_mode == mode_on)
		frame_open = false;
}

void meter_thread(void*)
{
	const u64 second = CPU::qpc_freq;
	u64 next = 0, window_start = 0, sum = 0, queue_sum = 0;
	u32 window_generation = 0, window_activation = 0, settle = 0, count = 0;
	meter_view window_view{};
	bool stable_view = false;
	while (WaitForSingleObject(meter_work, INFINITE) == WAIT_OBJECT_0)
	{
		const u64 value = ++next;
		const u32 slot = u32((value - 1) % meter_slots);
		auto frame = meter_frames[slot];
		u64 completed = frame.fence->GetCompletedValue();
		if (completed < value)
		{
			WaitForSingleObject(meter_events[slot], 1000);
			// A timed-out notification from an earlier use of the slot may still wake the event.
			completed = frame.fence->GetCompletedValue();
		}
		const u64 now = CPU::QPC();
		frame.fence->Release();
		--meter_pending;
		if (completed == UINT64_MAX || completed < value || frame.gpu_pending < 0 ||
			frame.activation != window_activation || frame.generation != window_generation)
		{
			window_generation = frame.generation;
			window_activation = frame.activation;
			settle = meter_settle_frames;
		}
		if (settle)
		{
			--settle;
			window_start = now;
			sum = 0;
			queue_sum = 0;
			count = 0;
			continue;
		}
		if (!count)
		{
			window_view = frame.view;
			stable_view = true;
		}
		stable_view = stable_view && window_view.matches(frame.view);
		sum += now - frame.start;
		queue_sum += frame.gpu_pending;
		++count;
		if (now - window_start >= second)
		{
			std::lock_guard<std::mutex> lock(meter_results_mutex);
			auto& result = meter_results[frame.mode];
			result.sample.ms = float(double(sum) / double(count) * 1000.0 / double(second));
			result.sample.fps = float(double(count) * double(second) / double(now - window_start));
			result.sample.gpu_pending = float(double(queue_sum) / double(count));
			result.sample.same_view = stable_view;
			result.generation = frame.generation;
			result.activation = frame.activation;
			result.updated = now;
			result.view = window_view;
			window_start = now;
			sum = 0;
			queue_sum = 0;
			count = 0;
		}
	}
}

bool meter_ready()
{
	if (meter_failed)
		return false;
	if (meter_fence)
		return true;

	ID3D11Device5* device = nullptr;
	meter_failed = FAILED(HW.pDevice->QueryInterface(__uuidof(ID3D11Device5), (void**)&device)) ||
		FAILED(device->CreateFence(meter_value, D3D11_FENCE_FLAG_NONE, __uuidof(ID3D11Fence), (void**)&meter_fence)) ||
		FAILED(HW.pContext->QueryInterface(__uuidof(ID3D11DeviceContext4), (void**)&meter_context));
	_RELEASE(device);
	if (meter_failed)
	{
		_RELEASE(meter_fence);
		return false;
	}

	if (!meter_work)
	{
		meter_work = CreateSemaphoreW(nullptr, 0, meter_slots, nullptr);
		for (HANDLE& event : meter_events)
			event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (!meter_work || std::any_of(std::begin(meter_events), std::end(meter_events), [](HANDLE event) { return !event; }))
		{
			for (HANDLE& event : meter_events)
				if (event)
					CloseHandle(event);
			if (meter_work)
				CloseHandle(meter_work);
			meter_work = nullptr;
			meter_failed = true;
			return false;
		}
		thread_spawn(meter_thread, "Latency meter", 0, nullptr);
	}
	return true;
}

void meter_present_begin()
{
	if (!meter_requested || !meter_frame_start || !meter_ready())
		return;
	if (meter_pending >= long(meter_slots))
	{
		restart_meter();
		return;
	}

	const u64 value = meter_value + 1;
	const u32 slot = u32((value - 1) % meter_slots);
	ResetEvent(meter_events[slot]);
	if (FAILED(meter_fence->SetEventOnCompletion(value, meter_events[slot])) ||
		FAILED(meter_context->Signal(meter_fence, value)))
	{
		meter_failed = true;
		return;
	}
	meter_value = value;
	meter_fence->AddRef();
	meter_frames[slot] = {meter_fence, meter_frame_start, applied_mode, generation, activation, meter_gpu_pending, current_view()};
	++meter_pending;
	ReleaseSemaphore(meter_work, 1, nullptr);
}

void meter_frame_begin()
{
	if (!meter_active || meter_frame_start || meter_failed)
		return;
	meter_gpu_pending = -1;
	if (meter_fence && meter_value > meter_first_value)
	{
		const u64 completed = meter_fence->GetCompletedValue();
		if (completed >= meter_first_value && completed <= meter_value)
			meter_gpu_pending = int(meter_value - completed);
	}
	meter_frame_start = CPU::QPC();
}

void send_marker(NV_LATENCY_MARKER_TYPE type)
{
	NV_LATENCY_MARKER_PARAMS params = {};
	params.version = NV_LATENCY_MARKER_PARAMS_VER;
	params.frameID = frame_id;
	params.markerType = type;
	NvAPI_D3D_SetLatencyMarker(HW.pDevice, &params);
}

void set_frame_queue(UINT frames)
{
	IDXGIDevice1* dxgi = nullptr;
	if (SUCCEEDED(HW.pDevice->QueryInterface(__uuidof(IDXGIDevice1), (void**)&dxgi)))
	{
		dxgi->SetMaximumFrameLatency(frames);
		dxgi->Release();
	}
}

void apply_settings(int fps_limit)
{
	const u32 mode = ps_r__low_latency;
	const bool reflex_mode = mode == mode_reflex || mode == mode_reflex_boost;
	const u32 interval_us = reflex_mode && fps_limit > 0 ? 1000000u / u32(fps_limit) : 0u;
	if (HW.pDevice == applied_device && mode == applied_mode && interval_us == applied_interval_us)
		return;

	applied_device = HW.pDevice;
	applied_mode = mode;
	applied_interval_us = interval_us;
	++activation;
	meter_frame_start = 0;
	frame_open = false;
	render_open = false;
	reset_wait();

	// Off and never started: neither DXGI nor NVAPI is touched.
	if (mode == mode_off && !queue_lowered && !reflex_active)
		return;

	if (mode == mode_on || queue_lowered)
	{
		set_frame_queue(mode == mode_on ? 1 : dxgi_default_queue);
		queue_lowered = mode == mode_on;
	}

	if (reflex_mode || reflex_active)
	{
		NvAPI_Status status = NvAPI_Initialize();
		if (status == NVAPI_OK)
		{
			NV_SET_SLEEP_MODE_PARAMS params = {};
			params.version = NV_SET_SLEEP_MODE_PARAMS_VER;
			params.bLowLatencyMode = reflex_mode;
			params.bLowLatencyBoost = mode == mode_reflex_boost;
			params.minimumIntervalUs = interval_us;
			status = NvAPI_D3D_SetSleepMode(HW.pDevice, &params);
		}
		reflex_active = reflex_mode && status == NVAPI_OK;
		if (reflex_mode && !reflex_active)
			Msg("! NVIDIA Reflex is not available on this system (NVAPI status %d)", int(status));
	}

	Msg("* r__low_latency: %s", reflex_active ? (mode == mode_reflex_boost ? "NVIDIA Reflex + boost" : "NVIDIA Reflex") :
		mode == mode_on ? "on" : "off");
}

// Leave the last 0.5 ms to a spin so the timer does not routinely overshoot the deadline.
void wait_precise(u64 deadline, u64 now)
{
	if (deadline <= now)
		return;
	const double us = double(deadline - now) * 1000000.0 / double(CPU::qpc_freq);
	if (us > 1000.0)
	{
		static HANDLE timer = [] {
			HANDLE precise = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
			return precise ? precise : CreateWaitableTimerW(nullptr, FALSE, nullptr);
		}();
		LARGE_INTEGER due;
		due.QuadPart = -LONGLONG((us - 500.0) * 10.0);
		if (!timer || !SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) ||
			WaitForSingleObject(timer, INFINITE) != WAIT_OBJECT_0)
			Sleep(DWORD((us - 500.0) / 1000.0));
	}
	while (CPU::QPC() < deadline)
		_mm_pause();
}
}

namespace low_latency
{
using frame_limit = IRenderDeviceRender::latency_frame_limit;

void reset_pacing()
{
	reset_wait();
	if (meter_active || meter_requested)
		restart_meter();
	meter_active = false;
	meter_requested = false;
}

frame_limit frame_begin(int fps_limit)
{
	apply_settings(fps_limit);
	const bool vsync = psDeviceFlags.test(rsVSync);
	if (fps_limit != generation_limit || vsync != generation_vsync)
	{
		generation_limit = fps_limit;
		generation_vsync = vsync;
		restart_meter();
		reset_wait();
	}

	const bool engine_limit = applied_mode == mode_on && fps_limit > 0;
	// Pacing is per Present. The explicit cap still applies to every update, including scope passes.
	const bool start_present_frame = (reflex_active || applied_mode == mode_on) && !frame_open;
	if (engine_limit || start_present_frame)
	{
		const u64 wait_start = CPU::QPC();
		if (reflex_active)
		{
			NvAPI_D3D_Sleep(HW.pDevice);
			++frame_id;
			send_marker(SIMULATION_START);
		}
		else
		{
			u64 gpu_deadline = wait_start;
			// Present can block on vblank with VSync. Its duration only drives pacing with VSync off.
			if (start_present_frame && !vsync)
				gpu_deadline += u64(wait_us * double(CPU::qpc_freq) / 1000000.0);
			u64 cap_deadline = wait_start;
			if (engine_limit && last_limited_start)
				cap_deadline = _max(wait_start, last_limited_start + CPU::qpc_freq / u32(fps_limit));
			wait_precise(_max(gpu_deadline, cap_deadline), wait_start);
			const u64 now = CPU::QPC();
			if (engine_limit)
				last_limited_start = now;
		}
		if (start_present_frame)
		{
			frame_open = true;
			render_open = false;
		}
	}
	meter_frame_begin();
	if (engine_limit)
		return frame_limit::before_input;
	return reflex_active ? frame_limit::driver : frame_limit::late;
}

void render_begin()
{
	if (reflex_active && frame_open && !render_open)
	{
		send_marker(SIMULATION_END);
		send_marker(RENDERSUBMIT_START);
		render_open = true;
	}
}

void present_begin()
{
	if ((meter_active || meter_requested || applied_mode == mode_on) && (Device.dwPrecacheFrame || !g_loading_events.empty()))
		reset_pacing();
	meter_present_begin();
	if (!frame_open)
		return;
	if (reflex_active)
	{
		send_marker(RENDERSUBMIT_END);
		send_marker(PRESENT_START);
	}
	present_start = CPU::QPC();
}

void present_end(bool presented)
{
	const bool tune_wait = frame_open && !reflex_active && !psDeviceFlags.test(rsVSync);
	const u64 blocked_ticks = tune_wait && presented ? CPU::QPC() - present_start : 0;
	if (meter_active != meter_requested || (meter_active && !presented))
		restart_meter();
	meter_frame_start = 0;
	meter_active = presented && meter_requested;
	meter_requested = false;
	if (!frame_open)
		return;
	if (reflex_active)
		send_marker(PRESENT_END);
	else if (!presented)
		wait_us = 0.0;
	else if (tune_wait)
	{
		// Slowly up, quickly back: a starved GPU costs FPS, a little extra wait in Present costs almost nothing.
		const double block_us = double(blocked_ticks) * 1000000.0 / double(CPU::qpc_freq);
		const double error_us = block_us - present_block_target_us;
		wait_us = std::clamp(wait_us + error_us * (error_us > 0.0 ? 0.05 : 0.5), 0.0, wait_max_us);
	}
	frame_open = false;
	render_open = false;
}

void device_destroyed()
{
	reset_pacing();
	applied_device = nullptr;
	queue_lowered = false;
	reflex_active = false;
	frame_open = false;
	render_open = false;
	_RELEASE(meter_context);
	_RELEASE(meter_fence);
	meter_failed = false;
}

void report(IRenderDeviceRender::latency_report& out, bool measure)
{
	static_assert(mode_count == sizeof(out.modes) / sizeof(out.modes[0]), "one sample per mode");
	if (measure)
		meter_requested = true;
	out.mode = ps_r__low_latency;
	out.reflex_missing = out.mode == applied_mode && (out.mode == mode_reflex || out.mode == mode_reflex_boost) &&
		!reflex_active;
	out.cannot_measure = meter_failed;
	if (!measure || meter_failed)
		return;
	if (out.mode == applied_mode)
		out.gpu_pending = meter_gpu_pending;
	std::lock_guard<std::mutex> lock(meter_results_mutex);
	const u64 now = CPU::QPC();
	const auto view = current_view();
	for (u32 mode = 0; mode < mode_count; ++mode)
	{
		const auto& result = meter_results[mode];
		if (!result.updated || result.generation != generation)
			continue;
		auto& sample = out.modes[mode];
		sample = result.sample;
		sample.age_seconds = u32((now - result.updated) / CPU::qpc_freq);
		sample.same_view = sample.same_view && result.view.matches(view);
		if (mode == out.mode)
			out.current_sample = mode == applied_mode && result.activation == activation && sample.age_seconds < 2;
	}
}
}
