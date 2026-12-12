#include "stdafx.h"
#pragma hdrstop



#include "SoundRender_Cache.h"
#include "../xrCore/quark_memory_management.h"

CSoundRender_Cache::CSoundRender_Cache()
{
	data = NULL;
	c_storage = NULL;
	c_begin = NULL;
	c_end = NULL;
	_total = 0;
	_line = 0;
	_count = 0;
}

CSoundRender_Cache::~CSoundRender_Cache()
{
}


void CSoundRender_Cache::move2top(cache_line* line)
{
	VERIFY(line);
	if (line == c_begin) return; // already at top

	// track end
	if (line == c_end) c_end = c_end->prev;

	// cut 
	cache_line* prev = line->prev;
	cache_line* next = line->next;
	if (prev) prev->next = next;
	if (next) next->prev = prev;

	// register at top
	line->prev = NULL;
	line->next = c_begin;

	// track begin
	c_begin->prev = line;
	c_begin = line;

	// internal verify
	VERIFY(c_begin->prev == NULL);
	VERIFY(c_end->next == NULL);
}

BOOL CSoundRender_Cache::request(cache_cat& cat, u32 id)
{
	// 1. check if cached version available
	id %= cat.size;
	//.	R_ASSERT		(id<cat.size);
	u16& cptr = cat.table[id];
	if (CAT_FREE != cptr)
	{
		// cache line exists - change it's priority and return
		_stat_hit ++;
		cache_line* L = c_storage + cptr;
		move2top(L);
		touch_line(L);
		return FALSE;
	}

	// 2. purge oldest item + move it to top
	_stat_miss ++;
	move2top(c_end);
	if (c_begin->loopback)
	{
		*c_begin->loopback = CAT_FREE;
		c_begin->loopback = NULL;
	}

	touch_line(c_begin);
	// 3. associate
	cptr = c_begin->id;
	c_begin->loopback = &cptr;

	// 4. fill with data
	return TRUE;
}

void CSoundRender_Cache::touch_line(const cache_line* line)
{
    if (!virtual_storage)
        return;

    const size_t offset = size_t(line->id) * _line;
    const size_t first = offset / page_size;
    const size_t last = (offset + _line - 1) / page_size;
    const u64 stamp = GetTickCount64() + 1;
    for (size_t page = first; page <= last; ++page)
    {
        if (!last_touch[page])
        {
            void* committed = VirtualAlloc(data + page * page_size, page_size, MEM_COMMIT, PAGE_READWRITE);
            R_ASSERT2(committed, "Sound cache page commit failed");
            committed_bytes += page_size;
        }
        last_touch[page] = stamp;
    }
}

void CSoundRender_Cache::maintain()
{
    // Called by the audio owner after all fill_block copies. OpenAL owns its
    // submitted buffers, so no decoder or playback pointer borrows these pages.
    if (!virtual_storage || committed_bytes <= (8u << 20) || !quark_memory::enabled())
        return;
    const u64 now = GetTickCount64();
    if (now < next_scan)
        return;

    if (now >= next_pressure_poll)
    {
        MEMORYSTATUSEX status = {};
        status.dwLength = sizeof(status);
        if (GlobalMemoryStatusEx(&status))
            low_memory = quark_memory::under_pressure(status.ullTotalPhys >> 20,
                status.ullAvailPhys >> 20, status.ullAvailPageFile >> 20, low_memory);
        next_pressure_poll = now + quark_memory::pressure_poll_interval_ms;
    }
    next_scan = now + (low_memory ? 10 : 50);
    if (!low_memory && committed_bytes <= (64u << 20))
        return;

    const size_t pages = reserved_bytes / page_size;
    const u64 grace = low_memory ? 90000 : 300000;
    // Bound both the search and OS work per audio update. No cache-wide purge.
    for (size_t n = 0; n < 64 && n < pages; ++n)
    {
        const size_t page = scan_page;
        if (++scan_page == pages)
            scan_page = 0;
        if (!last_touch[page] || now < last_touch[page] + grace)
            continue;

        const size_t begin = page * page_size;
        if (!VirtualFree(data + begin, page_size, MEM_DECOMMIT))
            return;
        last_touch[page] = 0;
        committed_bytes -= page_size;

        // A PCM line may span two regions. Touching it protects both, and
        // dropping either invalidates the entire line in its source table.
        const size_t end = _min(begin + page_size, size_t(_total));
        for (size_t i = begin / _line; i <= (end - 1) / _line; ++i)
        {
            cache_line& line = c_storage[i];
            if (line.loopback)
            {
                *line.loopback = CAT_FREE;
                line.loopback = nullptr;
            }
        }
        return;
    }
}

void CSoundRender_Cache::initialize(u32 total_kb, u32 bytes_per_line)
{
    R_ASSERT(bytes_per_line);
    _line = bytes_per_line;
    // Preserve the existing console/config capacity multiplier. u16 CAT entries
    // cannot represent more slots, including on high-RAM automatic presets.
    const u64 requested = static_cast<u64>(total_kb) * 2048ull / bytes_per_line + 1;
    _count = static_cast<u32>(_min(requested, static_cast<u64>(CAT_FREE - 1)));
    R_ASSERT(static_cast<u64>(_count) * _line <= 0xffffffffull);
    _total = _count * _line;
    SYSTEM_INFO info = {};
    GetSystemInfo(&info);
    // Commit at least 64 KiB per cold miss to amortize the OS call, while
    // unused PCM capacity remains only an address-space reservation.
    page_size = _max(static_cast<size_t>(info.dwPageSize), size_t(64 * 1024));
    reserved_bytes = (static_cast<size_t>(_total) + page_size - 1) / page_size * page_size;
    data = static_cast<u8*>(VirtualAlloc(nullptr, reserved_bytes, MEM_RESERVE, PAGE_READWRITE));
    virtual_storage = data != nullptr;
    if (!virtual_storage)
        data = xr_alloc<u8>(_total);
    if (virtual_storage)
    {
        last_touch = xr_alloc<u64>(reserved_bytes / page_size);
        ZeroMemory(last_touch, sizeof(u64) * (reserved_bytes / page_size));
    }
    c_storage = xr_alloc<cache_line>(_count);
    Msg("* sound : cache capacity: %d kb, %d lines, %d bpl, lazy=%u", _total / 1024, _count, _line, virtual_storage);
    format();
}

void CSoundRender_Cache::disconnect()
{
	// disconnect from CATs
	for (u32 it = 0; it < _count; it++)
	{
		cache_line* L = c_storage + it;
		if (L->loopback)
		{
			*L->loopback = CAT_FREE;
			L->loopback = NULL;
		}
	}
}

void CSoundRender_Cache::format()
{
	// format structs
	for (u32 it = 0; it < _count; it++)
	{
		cache_line* L = c_storage + it;
		L->prev = (0 == it) ? NULL : c_storage + it - 1;
		L->next = ((_count - 1) == it) ? NULL : c_storage + it + 1;
		L->data = data + it * _line;
		L->loopback = NULL;
		L->id = u16(it);
	}

	// start-end
	c_begin = c_storage + 0;
	c_end = c_storage + _count - 1;
}

void CSoundRender_Cache::purge()
{
	disconnect(); // disconnect from CATs
	format(); // format
    if (virtual_storage)
    {
        const BOOL decommitted = VirtualFree(data, reserved_bytes, MEM_DECOMMIT);
        R_ASSERT2(decommitted, "Sound cache page decommit failed");
        ZeroMemory(last_touch, sizeof(u64) * (reserved_bytes / page_size));
        committed_bytes = 0;
    }
}

void CSoundRender_Cache::destroy()
{
	disconnect();
	if (virtual_storage)
    {
        const BOOL released = VirtualFree(data, 0, MEM_RELEASE);
        R_ASSERT2(released, "Sound cache reservation release failed");
        data = nullptr;
    }
    else
        xr_free(data);
    virtual_storage = false;
    xr_free(last_touch);
    reserved_bytes = committed_bytes = page_size = scan_page = 0;
    next_scan = next_pressure_poll = 0;
    low_memory = false;
	xr_free(c_storage);
	c_begin = NULL;
	c_end = NULL;
	_total = 0;
	_line = 0;
	_count = 0;
}

void CSoundRender_Cache::cat_create(cache_cat& cat, u32 bytes)
{
	cat.size = bytes / _line;
	if (bytes % _line) cat.size += 1;
	u32 allocsize = (cat.size & 1) ? cat.size + 1 : cat.size;
	cat.table = xr_alloc<u16>(allocsize);
	Memory.mem_fill32(cat.table, 0xffffffff, allocsize / 2);
}

void CSoundRender_Cache::cat_destroy(cache_cat& cat)
{
	xr_free(cat.table);
	cat.size = 0;
}
