// LocatorAPI.cpp: implementation of the CLocatorAPI class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#pragma hdrstop

#pragma warning(disable:4995)
#include <direct.h>
#include <fcntl.h>
#include <sys\stat.h>
#include <filesystem>
#pragma warning(default:4995)

#include "FS_internal.h"
#include "stream_reader.h"
#include "file_stream_reader.h"

const u32 BIG_FILE_READER_WINDOW_SIZE = 1024 * 1024;

//typedef void DUMMY_STUFF (const void*,const u32&,void*);
//XRCORE_API DUMMY_STUFF *g_temporary_stuff = 0;

# pragma warning(push)
# pragma warning(disable:4995)
# include <malloc.h>
# pragma warning(pop)

CLocatorAPI* xr_FS = NULL;

#ifdef _EDITOR
# define FSLTX "fs.ltx"
#else
# define FSLTX "fsgame.ltx"
#endif

std::filesystem::path fsRoot;

struct _open_file
{
	union
	{
		IReader* _reader;
		CStreamReader* _stream_reader;
	};

	shared_str _fn;
	u32 _used;

	_open_file() : _reader(NULL), _used(0)
	{
	}
};

template <typename T>
struct eq_pointer;

template <>
struct eq_pointer<IReader>
{
	IReader* _val;

	eq_pointer(IReader* p) : _val(p)
	{
	}

	bool operator ()(const _open_file& itm) const
	{
		return (_val == itm._reader);
	}
};

template <>
struct eq_pointer<CStreamReader>
{
	CStreamReader* _val;

	eq_pointer(CStreamReader* p) : _val(p)
	{
	}

	bool operator ()(const _open_file& itm) const
	{
		return (_val == itm._stream_reader);
	}
};

struct eq_fname_free
{
	shared_str _val;
	eq_fname_free(shared_str s) { _val = s; }

	bool operator ()(const _open_file& itm) const
	{
		return (_val == itm._fn && itm._reader == NULL);
	}
};

struct eq_fname_check
{
	shared_str _val;
	eq_fname_check(shared_str s) { _val = s; }

	bool operator ()(const _open_file& itm) const
	{
		return (_val == itm._fn && itm._reader != NULL);
	}
};

XRCORE_API xr_vector<_open_file> g_open_files;

#ifdef PROFILE_CRITICAL_SECTIONS
static xrCriticalSection g_open_files_lock(MUTEX_PROFILE_ID(g_open_files));
#else
static xrCriticalSection g_open_files_lock;
#endif

// Caller must hold g_open_files_lock.
static _open_file& find_free_item_locked(const shared_str& _fname)
{
	xr_vector<_open_file>::iterator it = std::find_if(g_open_files.begin(), g_open_files.end(), eq_fname_free(_fname));
	if (it == g_open_files.end())
	{
		g_open_files.resize(g_open_files.size() + 1);
		_open_file& _of = g_open_files.back();
		_of._fn = _fname;
		_of._used = 0;
		return _of;
	}
	return *it;
}

static void setup_reader(CStreamReader* _r, _open_file& _of)
{
	_of._stream_reader = _r;
}

static void setup_reader(IReader* _r, _open_file& _of)
{
	_of._reader = _r;
}

template <typename T>
void _register_open_file(T* _r, LPCSTR _fname)
{
	if (!_r || !_fname || !_fname[0])
		return;

	xr_string filename = _fname;
	bool already_open = false;
	{
		xrCriticalSectionGuard guard(g_open_files_lock);
		shared_str f = filename.c_str();

		already_open = std::find_if(g_open_files.begin(), g_open_files.end(), eq_fname_check(f)) != g_open_files.end();

		_open_file& _of = find_free_item_locked(f);
		setup_reader(_r, _of);
		_of._used += 1;
	}

	// Do not call the logging subsystem while holding the file tracking lock.
	if (already_open)
		Log("file opened at least twice", filename.c_str());
}

template <typename T>
void _unregister_open_file(T* _r)
{
	if (!_r)
		return;

	bool found = false;
	{
		xrCriticalSectionGuard guard(g_open_files_lock);

		xr_vector<_open_file>::iterator it = std::find_if(g_open_files.begin(), g_open_files.end(), eq_pointer<T>(_r));
		if (it != g_open_files.end())
		{
			it->_reader = NULL;
			found = true;
		}
	}

	VERIFY2(found, "attempt to unregister an unknown file reader");
}

XRCORE_API void _dump_open_files(int mode)
{
	struct open_file_snapshot
	{
		xr_string filename;
		u32 used;
		bool opened;
	};

	xr_vector<open_file_snapshot> snapshot;
	{
		xrCriticalSectionGuard guard(g_open_files_lock);
		snapshot.reserve(g_open_files.size());

		for (const _open_file& file : g_open_files)
		{
			open_file_snapshot item;
			item.filename = file._fn.c_str() ? file._fn.c_str() : "";
			item.used = file._used;
			item.opened = file._reader != NULL;
			snapshot.push_back(item);
		}
	}

	bool bShow = false;
	if (mode == 1)
	{
		for (const open_file_snapshot& file : snapshot)
		{
			if (file.opened)
			{
				if (!bShow)
					Log("----opened files");

				bShow = true;
				Msg("[%d] fname:%s", file.used, file.filename.c_str());
			}
		}
	}
	else
	{
		Log("----un-used");
		for (const open_file_snapshot& file : snapshot)
		{
			if (!file.opened)
				Msg("[%d] fname:%s", file.used, file.filename.c_str());
		}
	}
	if (bShow)
		Log("----total count=", snapshot.size());
}

// Reuse directory metadata only while fsgame.ltx aliases are initialized.
// Registration is still replayed in the original depth-first order, including
// overlapping aliases: archive/loose-file precedence must not change.
bool ignore_name(const char* name);
bool ignore_path(const char* path);

struct CLocatorAPI::StartupScanCache
{
    struct Directory
    {
        FFVec entries;
        bool ignored = false;
        bool succeeded = false;
    };

    static constexpr size_t budget_bytes = 64u * 1024u * 1024u;
    size_t retained_bytes = 0;
    xr_unordered_map<xr_string, std::shared_ptr<Directory>> directories;

    static void enumerate(Directory& directory, LPCSTR path, bool need_check)
    {
        string_path scan_path;
        xr_strcpy(scan_path, sizeof(scan_path), path);
        xr_strcat(scan_path, ".xrignore");
        struct stat buffer;
        if (!stat(scan_path, &buffer))
        {
            directory.ignored = directory.succeeded = true;
            return;
        }
        xr_strcpy(scan_path, sizeof(scan_path), path);
        xr_strcat(scan_path, "*.*");
        _finddata_t data;
        const intptr_t handle = _findfirst(scan_path, &data);
        if (handle == -1)
            return;
        // Small mod directories must not consume a large reservation each.
        directory.entries.reserve(16);
        do
        {
            bool ignore = ignore_name(data.name);
            if (!ignore && need_check)
            {
                string1024 full_path;
                xr_strcpy(full_path, sizeof(full_path), path);
                xr_strcat(full_path, data.name);
                ignore = ignore_path(full_path);
            }
            if (!ignore)
                directory.entries.push_back(data);
        } while (_findnext(handle, &data) != -1);
        _findclose(handle);
        std::sort(directory.entries.begin(), directory.entries.end(),
            [](const _finddata_t& a, const _finddata_t& b) { return xr_strcmp(a.name, b.name) < 0; });
        directory.succeeded = true;
    }

    std::shared_ptr<Directory> acquire(LPCSTR path, bool need_check)
    {
        const auto found = directories.find(path);
        if (found != directories.end())
            return found->second;

        auto result = std::make_shared<Directory>();
        enumerate(*result, path, need_check);
        if (!result->succeeded || retained_bytes >= budget_bytes)
            return result;
        if (result->entries.capacity() > result->entries.size() * 2u + 16u)
            result->entries.shrink_to_fit();
        // Include vector capacity, key storage and conservative map/control-block
        // overhead. Oversized listings remain local and are never retained.
        const size_t cost = result->entries.capacity() * sizeof(_finddata_t) +
            sizeof(Directory) + xr_strlen(path) + 256u;
        if (cost <= budget_bytes - retained_bytes)
        {
            directories.emplace(path, result);
            retained_bytes += cost;
        }
        return result;
    }
};

CLocatorAPI::CLocatorAPI()
#ifdef PROFILE_CRITICAL_SECTIONS
    :m_auth_lock(MUTEX_PROFILE_ID(CLocatorAPI::m_auth_lock))
#endif // PROFILE_CRITICAL_SECTIONS
{
	m_Flags.zero();
	// get page size
	SYSTEM_INFO sys_inf;
	GetSystemInfo(&sys_inf);
	dwAllocGranularity = sys_inf.dwAllocationGranularity;
	m_iLockRescan = 0;
}

CLocatorAPI::~CLocatorAPI()
{
	VERIFY(0 == m_iLockRescan);
	_dump_open_files(1);
}

void CLocatorAPI::Register(LPCSTR name, u32 vfs, u32 crc, u32 ptr, u32 size_real, u32 size_compressed, u32 modif)
{
	xrSRWLockGuard guard(m_files_lock);
	register_file_unlocked(name, vfs, crc, ptr, size_real, size_compressed, modif);
}

void CLocatorAPI::register_file_unlocked(LPCSTR name, u32 vfs, u32 crc, u32 ptr, u32 size_real, u32 size_compressed, u32 modif)
{
	//Msg("Register[%d] [%s]",vfs,name);
	string256 temp_file_name;
	xr_strcpy(temp_file_name, sizeof(temp_file_name), name);
	xr_strlwr(temp_file_name);
	if (m_Flags.test(flReady))
		erase_negative_file_lookup_unlocked(temp_file_name);

	// Register file
	file desc;
	// desc.name = xr_strlwr(xr_strdup(name));
	desc.name = temp_file_name;
	desc.vfs = vfs;
	desc.crc = crc;
	desc.ptr = ptr;
	desc.size_real = size_real;
	desc.size_compressed = size_compressed;
	desc.modif = modif & (~u32(0x3));
	// Msg("registering file %s - %d", name, size_real);
	// if file already exist - update info
	files_it I = m_files.find(desc);
	if (I != m_files.end())
	{
		//. Msg("-- file already scanned [%s]", I->name);
		desc.name = I->name;

		// sad but true, performance option
		// correct way is to erase and then insert new record:
		const_cast<file&>(*I) = desc;
		return;
	}
	else
	{
		desc.name = xr_strdup(desc.name);
	}

	// otherwise insert file
	m_files.insert(desc);

	// Try to register folder(s)
	string_path temp;
	xr_strcpy(temp, sizeof(temp), desc.name);
	string_path path;
	string_path folder;
	u32 vfs_id = vfs;
	while (temp[0] && temp[1])
	{
		_splitpath(temp, path, folder, 0, 0);
		xr_strcat(path, folder);
		if (file_find_it_unlocked(path) == m_files.end())
		{
			desc.name = xr_strdup(path);
			desc.vfs = vfs_id;
			desc.ptr = 0;
			desc.size_real = 0;
			desc.size_compressed = 0;
			desc.modif = u32(-1);
			std::pair<files_it, bool> I = m_files.insert(desc);

			R_ASSERT(I.second);
			if (m_Flags.test(flReady))
				erase_negative_file_lookup_unlocked(desc.name);
		}
		xr_strcpy(temp, sizeof(temp), path);
		if (xr_strlen(temp)) temp[xr_strlen(temp) - 1] = 0;
		vfs_id = 0xffffffff;
	}
}

IReader* open_chunk(void* ptr, u32 ID)
{
	BOOL res;
	u32 dwType, dwSize;
	DWORD read_byte;
	u32 pt = SetFilePointer(ptr, 0, 0, FILE_BEGIN);
	VERIFY(pt != INVALID_SET_FILE_POINTER);
	while (true)
	{
		res = ReadFile(ptr, &dwType, 4, &read_byte, 0);
		if (read_byte == 0)
			return NULL;
		//. VERIFY(res&&(read_byte==4));

		res = ReadFile(ptr, &dwSize, 4, &read_byte, 0);
		if (read_byte == 0)
			return NULL;
		//. VERIFY(res&&(read_byte==4));

		if ((dwType & (~CFS_CompressMark)) == ID)
		{
			u8* src_data = xr_alloc<u8>(dwSize);
			res = ReadFile(ptr, src_data, dwSize, &read_byte, 0);
			VERIFY(res && (read_byte == dwSize));
			if (dwType & CFS_CompressMark)
			{
				BYTE* dest;
				unsigned dest_sz;
				// if (g_temporary_stuff)
				// g_temporary_stuff (src_data,dwSize,src_data);
				_decompressLZ(&dest, &dest_sz, src_data, dwSize);
				xr_free(src_data);
				return xr_new<CTempReader>(dest, dest_sz, 0);
			}
			else
			{
				return xr_new<CTempReader>(src_data, dwSize, 0);
			}
		}
		else
		{
			pt = SetFilePointer(ptr, dwSize, 0, FILE_CURRENT);
			if (pt == INVALID_SET_FILE_POINTER) return 0;
		}
	}
	return 0;
};


void CLocatorAPI::LoadArchive(archive& A, LPCSTR entrypoint)
{
	xrSRWLockGuard guard(m_files_lock);
	load_archive_unlocked(A, entrypoint);
}

void CLocatorAPI::load_archive_unlocked(archive& A, LPCSTR entrypoint)
{
	// Create base path
	string_path fs_entry_point;
	fs_entry_point[0] = 0;
	if (A.header)
	{
		shared_str read_path = A.header->r_string("header", "entry_point");
		if (0 == stricmp(read_path.c_str(), "gamedata"))
		{
			read_path = "$fs_root$";
			PathPairIt P = pathes.find(read_path.c_str());
			if (P != pathes.end())
			{
				FS_Path* root = P->second;
				// R_ASSERT3 (root, "path not found ", read_path.c_str());
				xr_strcpy(fs_entry_point, sizeof(fs_entry_point), root->m_Path);
			}
			xr_strcat(fs_entry_point, "gamedata\\");
		}
		else
		{
			string256 alias_name;
			alias_name[0] = 0;
			R_ASSERT2(*read_path.c_str() == '$', read_path.c_str());

			int count = sscanf(read_path.c_str(), "%[^\\]s", alias_name);
			R_ASSERT2(count == 1, read_path.c_str());

			PathPairIt P = pathes.find(alias_name);

			if (P != pathes.end())
			{
				FS_Path* root = P->second;
				// R_ASSERT3 (root, "path not found ", alias_name);
				xr_strcpy(fs_entry_point, sizeof(fs_entry_point), root->m_Path);
			}
			xr_strcat(fs_entry_point, sizeof(fs_entry_point), read_path.c_str() + xr_strlen(alias_name) + 1);
		}
	}
	else
	{
		R_ASSERT2(0, "unsupported");
		xr_strcpy(fs_entry_point, sizeof(fs_entry_point), A.path.c_str());
		if (strext(fs_entry_point))
			*strext(fs_entry_point) = 0;
	}
	if (entrypoint)
		xr_strcpy(fs_entry_point, sizeof(fs_entry_point), entrypoint);


	// DUMMY_STUFF *g_temporary_stuff_subst = NULL;
	//
	// if(strstr(A.path.c_str(),".xdb"))
	// {
	// g_temporary_stuff_subst = g_temporary_stuff;
	// g_temporary_stuff = NULL;
	// }

	// Read FileSystem
	A.open();
	IReader* hdr = open_chunk(A.hSrcFile, 1);
	R_ASSERT(hdr);
	RStringVec fv;
	while (!hdr->eof())
	{
		string_path name, full;
		string1024 buffer_start;
		u16 buffer_size = hdr->r_u16();
		VERIFY(buffer_size < sizeof(name) + 4 * sizeof(u32));
		VERIFY(buffer_size < sizeof(buffer_start));
		u8* buffer = (u8*)&*buffer_start;
		hdr->r(buffer, buffer_size);

		u32 size_real = *(u32*)buffer;
		buffer += sizeof(size_real);

		u32 size_compr = *(u32*)buffer;
		buffer += sizeof(size_compr);

		u32 crc = *(u32*)buffer;
		buffer += sizeof(crc);

		u32 name_length = buffer_size - 4 * sizeof(u32);
		Memory.mem_copy(name, buffer, name_length);
		name[name_length] = 0;
		buffer += buffer_size - 4 * sizeof(u32);

		u32 ptr = *(u32*)buffer;
		buffer += sizeof(ptr);

		strconcat(sizeof(full), full, fs_entry_point, name);

		register_file_unlocked(full, A.vfs_idx, crc, ptr, size_real, size_compr, 0);
	}
	hdr->close();

	// if(g_temporary_stuff_subst)
	// g_temporary_stuff = g_temporary_stuff_subst;
}

void CLocatorAPI::archive::open()
{
	// Open the file
	if (mapping)
		return;

	hSrcFile = CreateFile(*path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
	R_ASSERT(hSrcFile != INVALID_HANDLE_VALUE);
	HANDLE handle = CreateFileMapping(hSrcFile, 0, PAGE_READONLY, 0, 0, 0);
	R_ASSERT(handle != NULL);
	mapping = std::shared_ptr<void>(handle, [](void* handle) { CloseHandle(handle); });
	size = GetFileSize(hSrcFile, 0);
	R_ASSERT(size > 0);
}

void CLocatorAPI::archive::close()
{
	mapping.reset();
	if (hSrcFile)
		CloseHandle(hSrcFile);
	hSrcFile = NULL;
}

void CLocatorAPI::ProcessArchive(LPCSTR _path)
{
	archive candidate;
	candidate.path = _path;
	const auto already_indexed = [&]
	{
		for (const archive& entry : m_archives)
			if (entry.path == candidate.path)
				return true;
		return false;
	};
	{
		xrSRWLockGuard guard(m_files_lock, true);
		if (already_indexed())
			return;
	}

	candidate.open();
	BOOL auto_load = TRUE;
	IReader* hdr = open_chunk(candidate.hSrcFile, CFS_HeaderChunkID);
	if (hdr)
	{
		candidate.header = xr_new<CInifile>(hdr, "archive_header");
		hdr->close();
		auto_load = candidate.header->r_bool("header", "auto_load");
	}
	if (!auto_load && !strstr(Core.Params, "-auto_load_arch"))
		candidate.close();

	xrSRWLockGuard guard(m_files_lock);
	if (already_indexed())
	{
		xr_delete(candidate.header);
		candidate.close();
		return;
	}
	candidate.vfs_idx = static_cast<u32>(m_archives.size());
	m_archives.push_back(std::move(candidate));
	archive& added = m_archives.back();
	if (added.mapping)
		load_archive_unlocked(added, nullptr);
}

void CLocatorAPI::unload_archive(CLocatorAPI::archive& A)
{
	xr_vector<LPSTR> removed;
	{
		xrSRWLockGuard guard(m_files_lock);
		clear_file_lookup_cache_unlocked();
		for (auto it = m_files.begin(); it != m_files.end();)
		{
			if (it->vfs != A.vfs_idx)
			{
				++it;
				continue;
			}
			removed.push_back(LPSTR(it->name));
			it = m_files.erase(it);
		}
		A.close();
	}

	for (LPSTR name : removed)
	{
#ifndef MASTER_GOLD
		Msg("unregistering file [%s]", name);
#endif
		xr_free(name);
	}
}

bool CLocatorAPI::load_all_unloaded_archives()
{
	xrSRWLockGuard guard(m_files_lock);
	bool res = false;
	for (archive& A : m_archives)
	{
		if (!A.mapping)
		{
			load_archive_unlocked(A, nullptr);
			res = true;
		}
	}
	return res;
}

void CLocatorAPI::ProcessOne(LPCSTR path, const _finddata_t& entry, BOOL recurse)
{
	string_path N;
	xr_strcpy(N, sizeof(N), path);
	xr_strcat(N, entry.name);
	xr_strlwr(N);

	if (entry.attrib & _A_HIDDEN) return;

	if (entry.attrib & _A_SUBDIR)
	{
		if (!recurse) return;
		if (0 == xr_strcmp(entry.name, ".")) return;
		if (0 == xr_strcmp(entry.name, "..")) return;
		xr_strcat(N, "\\");
		Register(N, 0xffffffff, 0, 0, entry.size, entry.size, (u32)entry.time_write);
		Recurse(N, recurse);
	}
	else
	{
		if (strext(N) && (0 == strncmp(strext(N), ".db", 3) || 0 == strncmp(strext(N), ".xdb", 4)))
			ProcessArchive(N);
		else
			Register(N, 0xffffffff, 0, 0, entry.size, entry.size, (u32)entry.time_write);
	}
}

IC bool pred_str_ff(const _finddata_t& x, const _finddata_t& y)
{
	return xr_strcmp(x.name, y.name) < 0;
}


bool ignore_name(const char* _name)
{
	// ignore windows hidden thumbs.db
	if (0 == strcmp(_name, "Thumbs.db"))
		return true;

	// ignore processing ".svn" folders
	return (_name[0] == '.' && _name[1] == 's' && _name[2] == 'v' && _name[3] == 'n' && _name[4] == 0);
}

// we need to check for file existance
// because Unicode file names can
// be interpolated by FindNextFile()

bool ignore_path(const char* _path)
{
	HANDLE h = CreateFile(_path, 0, 0, NULL, OPEN_EXISTING,
	                      FILE_ATTRIBUTE_READONLY | FILE_FLAG_NO_BUFFERING, NULL);

	if (h != INVALID_HANDLE_VALUE)
	{
		CloseHandle(h);
		return false;
	}
	else
		return true;
}

bool CLocatorAPI::Recurse(const char* path, BOOL recurse)
{
    // Pin the listing across recursive cache rehashes and capacity fallback.
    std::shared_ptr<StartupScanCache::Directory> directory;
    if (m_startup_scan_cache)
        directory = m_startup_scan_cache->acquire(path, m_Flags.test(flNeedCheck));
    else
    {
        directory = std::make_shared<StartupScanCache::Directory>();
        StartupScanCache::enumerate(*directory, path, m_Flags.test(flNeedCheck));
    }
    if (!directory->succeeded)
        return false;
    if (directory->ignored)
        return true;
    for (const _finddata_t& entry : directory->entries)
        ProcessOne(path, entry, recurse);
    if (path && path[0] != 0)
        Register(path, 0xffffffff, 0, 0, 0, 0, 0);
    return true;
}

bool file_handle_internal(LPCSTR file_name, u32& size, int& file_handle);
void* FileDownload(LPCSTR file_name, const int& file_handle, u32& file_size);

/*void CLocatorAPI::setup_fs_path(LPCSTR fs_name, string_path& fs_path)
{
    xr_strcpy(fs_path, fs_name ? fs_name : "");
    LPSTR slash = strrchr(fs_path, '\\');
    if (!slash)
        slash = strrchr(fs_path, '/');
    if (!slash)
    {
        xr_strcpy(fs_path, "");
        return;
    }

    *(slash + 1) = 0;
}*/

static void searchForFsltx(const char* fs_name, string_path& fsltxPath)
{
	const char* realFsltxName = nullptr;
	if (fs_name)
	{
		realFsltxName = fs_name;
	}
	else
	{
		realFsltxName = FSLTX;
	}

	//try in working dir
	if (std::filesystem::exists(realFsltxName))
	{
		xr_strcpy(fsltxPath, realFsltxName);
		return;
	}

	auto tryPathFunc = [realFsltxName](std::filesystem::path possibleLocationFsltx,
	                                   string_path& fsltxPath) -> bool
	{
		possibleLocationFsltx.append(realFsltxName);

		if (std::filesystem::exists(possibleLocationFsltx))
		{
			xr_strcpy(fsltxPath, possibleLocationFsltx.generic_string().c_str());
			return true;
		}
		return false;
	};

	//try parent directory
	if (tryPathFunc("../", fsltxPath)) return;

	//same for application path (fix for launching the game from discord)
	if (tryPathFunc(Core.ApplicationPath, fsltxPath)) return;

	//parent directory again
	std::filesystem::path test_path;
	test_path.assign(Core.ApplicationPath);
	test_path.append("../");

	if (tryPathFunc(test_path, fsltxPath)) return;
}

IReader* CLocatorAPI::setup_fs_ltx(LPCSTR fs_name)
{
	string_path fs_path;
	memset(fs_path, 0, sizeof(fs_path));
	searchForFsltx(fs_name, fs_path);
	CHECK_OR_EXIT(fs_path[0] != 0,
	              make_string("Cannot find fsltx file: \"%s\"\nCheck your working directory", fs_name));
	xr_strlwr(fs_path);
	fsRoot = fs_path;
	fsRoot = std::filesystem::absolute(fsRoot);
	fsRoot = fsRoot.parent_path();

	Msg("using fs-ltx %s", fs_path);

	int file_handle;
	u32 file_size;
	IReader* result = nullptr;
	CHECK_OR_EXIT(file_handle_internal(fs_path, file_size, file_handle),
	              make_string("Cannot open file \"%s\".\nCheck your working folder.", fs_name));

	void* buffer = FileDownload(fs_path, file_handle, file_size);
	result = new CTempReader(buffer, (int)file_size, 0);

#ifdef DEBUG
	if (result && m_Flags.is(flBuildCopy | flReady))
		copy_file_to_build(result, fs_path);
#endif // DEBUG

	if (m_Flags.test(flDumpFileActivity))
		_register_open_file(result, fs_path);

	return (result);
}

void CLocatorAPI::_initialize(u32 flags, LPCSTR target_folder, LPCSTR fs_name)
{
	char _delimiter = '|'; //','
	if (m_Flags.is(flReady))return;
    std::unique_ptr<StartupScanCache> scan_cache;
    struct reset_scan_pointer
    {
        StartupScanCache*& pointer;
        ~reset_scan_pointer() { pointer = nullptr; }
    } reset_scan{m_startup_scan_cache};
#ifndef _EDITOR
    if (!(Core.Params && strstr(Core.Params, "-no_fs_scan_cache")))
    {
        scan_cache = std::make_unique<StartupScanCache>();
        m_startup_scan_cache = scan_cache.get();
    }
#endif
	CTimer t;
	t.Start();
	Log("Initializing File System...");
	size_t M1 = Memory.mem_usage();

	m_Flags.set(flags, TRUE);

	// scan root directory
	string4096 buf;

	// append application path
	if (m_Flags.is(flScanAppRoot))
		append_path("$app_root$", Core.ApplicationPath, nullptr, FALSE);


	//-----------------------------------------------------------
	// append application data path
	// target folder
	if (m_Flags.is(flTargetFolderOnly))
	{
		append_path("$target_folder$", target_folder, nullptr, TRUE);
	}
	else
	{
		IReader* pFSltx = setup_fs_ltx(fs_name);
		// append all pathes    
		string_path id, root, add, def, capt;
		const char *lp_add, *lp_def, *lp_capt;
		string16 b_v;
		string4096 temp;

		while (!pFSltx->eof())
		{
			pFSltx->r_string(buf, sizeof(buf));
			if (buf[0] == ';') continue;

			_GetItem(buf, 0, id, '=');

			if (!m_Flags.is(flBuildCopy) && (0 == xr_strcmp(id, "$build_copy$")))
				continue;

			_GetItem(buf, 1, temp, '=');
			int cnt = _GetItemCount(temp, _delimiter);
			R_ASSERT2(cnt >= 3, temp);
			u32 fl = 0;
			_GetItem(temp, 0, b_v, _delimiter);

			if (CInifile::IsBOOL(b_v))
				fl |= FS_Path::flRecurse;

			_GetItem(temp, 1, b_v, _delimiter);
			if (CInifile::IsBOOL(b_v))
				fl |= FS_Path::flNotif;

			_GetItem(temp, 2, root, _delimiter);
			_GetItem(temp, 3, add, _delimiter);
			_GetItem(temp, 4, def, _delimiter);
			_GetItem(temp, 5, capt, _delimiter);
			xr_strlwr(id);

			xr_strlwr(root);
			lp_add = (cnt >= 4) ? xr_strlwr(add) : nullptr;
			lp_def = (cnt >= 5) ? def : nullptr;
			lp_capt = (cnt >= 6) ? capt : nullptr;

			auto p_it = pathes.find(root);

			if (p_it == pathes.end() && xr_strcmp(root, "$fs_root$") == 0)
			{
				//Old good fsltx
				//replace root with predefined path
				//xr_strcpy(root, fsRoot.generic_string().c_str());
				FS_Path* P = new FS_Path(xr_strdup(fsRoot.generic_string().c_str()), nullptr, nullptr, nullptr, 0);
				pathes.insert(std::make_pair(xr_strdup("$fs_root$"), P));
				p_it = pathes.find(root);
			}

			FS_Path* P = new FS_Path((p_it != pathes.end()) ? p_it->second->m_Path : root, lp_add, lp_def, lp_capt, fl);
			Recurse(P->m_Path, fl & FS_Path::flRecurse);
			auto I = pathes.insert(std::make_pair(xr_strdup(id), P));
#ifndef DEBUG
			m_Flags.set(flCacheFiles, FALSE);
#endif // DEBUG

			//CHECK_OR_EXIT		(I.second,"The file 'fsgame.ltx' is corrupted (it contains duplicated lines).\nPlease reinstall the game or fix the problem manually.");
		}
		r_close(pFSltx);
		R_ASSERT(path_exist("$app_data_root$"));
	};


    // A runtime rescan must see changes made after startup. Drop metadata and
    // its memory before publishing the ready index or applying an overlay.
    m_startup_scan_cache = nullptr;
    scan_cache.reset();

	Msg("File System Ready...");
	size_t M2 = Memory.mem_usage();
	Msg("FS: %d files cached %d archives, %lldKb memory used.", m_files.size(), m_archives.size(), (M2 - M1) / 1024);

	m_Flags.set(flReady, TRUE);

	Msg("Init FileSystem %f sec", t.GetElapsed_sec());
	//-----------------------------------------------------------
	if (strstr(Core.Params, "-overlaypath"))
	{
		string1024 c_newAppPathRoot;
		sscanf(strstr(Core.Params, "-overlaypath ") + 13, "%[^ ] ", c_newAppPathRoot);
		FS_Path* pLogsPath = FS.get_path("$logs$");
		FS_Path* pAppdataPath = FS.get_path("$app_data_root$");


		if (pLogsPath) pLogsPath->_set_root(c_newAppPathRoot);
		if (pAppdataPath)
		{
			pAppdataPath->_set_root(c_newAppPathRoot);
			rescan_path(pAppdataPath->m_Path, pAppdataPath->m_Flags.is(FS_Path::flRecurse));
		}
	}

	//-----------------------------------------------------------

	CreateLog(0 != strstr(Core.Params, "-nolog"));
}

void CLocatorAPI::_destroy()
{
	CloseLog();
	xrSRWLockGuard guard(m_files_lock);
	clear_file_lookup_cache_unlocked();

	for (files_it I = m_files.begin(); I != m_files.end();)
	{
		char* str = LPSTR(I->name);
		I = m_files.erase(I);
		xr_free(str);
	}
	for (PathPairIt p_it = pathes.begin(); p_it != pathes.end(); p_it++)
	{
		char* str = LPSTR(p_it->first);
		xr_free(str);
		xr_delete(p_it->second);
	}
	pathes.clear();
	for (archives_it a_it = m_archives.begin(); a_it != m_archives.end(); a_it++)
	{
		xr_delete(a_it->header);
		a_it->close();
	}
	m_archives.clear();
}

const CLocatorAPI::file* CLocatorAPI::exist(const char* fn)
{
	check_pathes();
	xrSRWLockGuard guard(m_files_lock, true);
	return file_find_cached_unlocked(fn);
}

const CLocatorAPI::file* CLocatorAPI::exist(const char* path, const char* name)
{
	string_path temp;
	update_path(temp, path, name);
	return exist(temp);
}

const CLocatorAPI::file* CLocatorAPI::exist(string_path& fn, LPCSTR path, LPCSTR name)
{
	update_path(fn, path, name);
	return exist(fn);
}

const CLocatorAPI::file* CLocatorAPI::exist(string_path& fn, LPCSTR path, LPCSTR name, LPCSTR ext)
{
	string_path nm;
	strconcat(sizeof(nm), nm, name, ext);
	update_path(fn, path, nm);
	return exist(fn);
}

xr_vector<char*>* CLocatorAPI::file_list_open(const char* initial, const char* folder, u32 flags)
{
	string_path N;
	R_ASSERT(initial&&initial[0]);
	update_path(N, initial, folder);
	return file_list_open(N, flags);
}

xr_vector<char*>* CLocatorAPI::file_list_open(const char* _path, u32 flags)
{
	R_ASSERT(_path);
	VERIFY(flags);
	// проверить нужно ли пересканировать пути
	check_pathes();

	string_path N;

	if (path_exist(_path))
		update_path(N, _path, "");
	else
		xr_strcpy(N, sizeof(N), _path);

	file desc;
	desc.name = N;
	xrSRWLockGuard guard(m_files_lock, true);
	files_it I = m_files.find(desc);
	if (I == m_files.end()) return 0;

	xr_vector<char*>* dest = xr_new<xr_vector<char*>>();

	size_t base_len = xr_strlen(N);
	for (++I; I != m_files.end(); I++)
	{
		const file& entry = *I;
		if (0 != strncmp(entry.name, N, base_len)) break; // end of list
		const char* end_symbol = entry.name + xr_strlen(entry.name) - 1;
		if ((*end_symbol) != '\\')
		{
			// file
			if ((flags & FS_ListFiles) == 0) continue;

			const char* entry_begin = entry.name + base_len;
			if ((flags & FS_RootOnly) && strstr(entry_begin, "\\")) continue; // folder in folder
			dest->push_back(xr_strdup(entry_begin));
			LPSTR fname = dest->back();
			if (flags & FS_ClampExt) if (0 != strext(fname)) *strext(fname) = 0;
		}
		else
		{
			// folder
			if ((flags & FS_ListFolders) == 0)continue;
			const char* entry_begin = entry.name + base_len;

			if ((flags & FS_RootOnly) && (strstr(entry_begin, "\\") != end_symbol)) continue; // folder in folder

			dest->push_back(xr_strdup(entry_begin));
		}
	}
	return dest;
}

void CLocatorAPI::file_list_close(xr_vector<char*>*& lst)
{
	if (lst)
	{
		for (xr_vector<char*>::iterator I = lst->begin(); I != lst->end(); I++)
			xr_free(*I);
		xr_delete(lst);
	}
}

int CLocatorAPI::file_list(FS_FileSet& dest, LPCSTR path, u32 flags, LPCSTR mask)
{
	R_ASSERT(path);
	VERIFY(flags);
	// проверить нужно ли пересканировать пути
	check_pathes();

	string_path N;
	if (path_exist(path))
		update_path(N, path, "");
	else
		xr_strcpy(N, sizeof(N), path);

	file desc;
	desc.name = N;
	xrSRWLockGuard guard(m_files_lock, true);
	files_it I = m_files.find(desc);
	if (I == m_files.end()) return 0;

	SStringVec masks;
	_SequenceToList(masks, mask);
	BOOL b_mask = !masks.empty();

	size_t base_len = xr_strlen(N);
	for (++I; I != m_files.end(); ++I)
	{
		const file& entry = *I;
		if (0 != strncmp(entry.name, N, base_len)) break; // end of list
		LPCSTR end_symbol = entry.name + xr_strlen(entry.name) - 1;
		if ((*end_symbol) != '\\')
		{
			// file
			if ((flags & FS_ListFiles) == 0) continue;
			LPCSTR entry_begin = entry.name + base_len;
			if ((flags & FS_RootOnly) && strstr(entry_begin, "\\")) continue; // folder in folder
			// check extension
			if (b_mask)
			{
				bool bOK = false;
				for (SStringVecIt it = masks.begin(); it != masks.end(); it++)
				{
					if (PatternMatch(entry_begin, it->c_str()))
					{
						bOK = true;
						break;
					}
				}
				if (!bOK) continue;
			}
			FS_File file;
			if (flags & FS_ClampExt)
				file.name = EFS.ChangeFileExt(entry_begin, "");
			else
				file.name = entry_begin;
			u32 fl = (entry.vfs != 0xffffffff ? FS_File::flVFS : 0);
			file.size = entry.size_real;
			file.time_write = entry.modif;
			file.attrib = fl;
			dest.insert(file);
		}
		else
		{
			// folder
			if ((flags & FS_ListFolders) == 0) continue;
			LPCSTR entry_begin = entry.name + base_len;

			if ((flags & FS_RootOnly) && (strstr(entry_begin, "\\") != end_symbol)) continue; // folder in folder
			u32 fl = FS_File::flSubDir | (entry.vfs ? FS_File::flVFS : 0);
			dest.insert(FS_File(entry_begin, entry.size_real, entry.modif, fl));
		}
	}
	return dest.size();
}

void CLocatorAPI::check_cached_files(LPSTR fname, const u32& fname_size, const file& desc, LPCSTR& source_name)
{
	string_path fname_copy;
	if (pathes.size() <= 1)
		return;

	if (!path_exist("$server_root$"))
		return;

	LPCSTR path_base = get_path("$server_root$")->m_Path;
	u32 len_base = xr_strlen(path_base);
	LPCSTR path_file = fname;
	u32 len_file = xr_strlen(path_file);
	if (len_file <= len_base)
		return;

	if ((len_base == 1) && (*path_base == '\\'))
		len_base = 0;

	if (0 != memcmp(path_base, fname, len_base))
		return;

	BOOL bCopy = FALSE;

	string_path fname_in_cache;
	update_path(fname_in_cache, "$cache$", path_file + len_base);
	u32 cached_age = 0;
	{
		xrSRWLockGuard guard(m_files_lock, true);
		const files_it fit = file_find_it_unlocked(fname_in_cache);
		bCopy = fit == m_files.end() || fit->size_real != desc.size_real || fit->modif != desc.modif;
		if (fit != m_files.end())
			cached_age = fit->modif;
	}
	if (bCopy && cached_age)
		Msg("copy: db[%X],cache[%X] - '%s', ", desc.modif, cached_age, fname);

	// copy if need
	if (bCopy)
	{
		IReader* _src;
		if (desc.size_real < 256 * 1024) _src = xr_new<CFileReader>(fname);
		else _src = xr_new<CVirtualFileReader>(fname);
		IWriter* _dst = xr_new<CFileWriter>(fname_in_cache, false);
		_dst->w(_src->pointer(), _src->length());
		xr_delete(_dst);
		xr_delete(_src);
		set_file_age(fname_in_cache, desc.modif);
		Register(fname_in_cache, 0xffffffff, 0, 0, desc.size_real, desc.size_real, desc.modif);
	}

	// Use
	source_name = &fname_copy[0];
	xr_strcpy(fname_copy, sizeof(fname_copy), fname);
	xr_strcpy(fname, fname_size, fname_in_cache);
}

void CLocatorAPI::file_from_cache_impl(IReader*& R, LPSTR fname, const file& desc, shared_str* origin)
{
	if (desc.size_real < 16 * 1024)
	{
		R = xr_new<CFileReader>(fname, origin);
		return;
	}

	R = xr_new<CVirtualFileReader>(fname, origin);
}

void CLocatorAPI::file_from_cache_impl(CStreamReader*& R, LPSTR fname, const file& desc, shared_str*)
{
	CFileStreamReader* r = xr_new<CFileStreamReader>();
	r->construct(fname, BIG_FILE_READER_WINDOW_SIZE);
	R = r;
}

template <typename T>
void CLocatorAPI::file_from_cache(T*& R, LPSTR fname, const u32& fname_size, const file& desc, LPCSTR& source_name, shared_str* origin)
{
#ifdef DEBUG
    if (m_Flags.is(flCacheFiles))
        check_cached_files(fname, fname_size, desc, source_name);
#endif // DEBUG

	file_from_cache_impl(R, fname, desc, origin);
}

void CLocatorAPI::file_from_archive(IReader*& R, LPCSTR fname, const file_open_data& data)
{
	const file& desc = data.desc;
	u32 start = (desc.ptr / dwAllocGranularity) * dwAllocGranularity;
	u32 end = (desc.ptr + desc.size_compressed) / dwAllocGranularity;
	if ((desc.ptr + desc.size_compressed) % dwAllocGranularity) end += 1;
	end *= dwAllocGranularity;
	if (end > data.archive_size) end = data.archive_size;
	u32 sz = (end - start);
	u8* ptr = (u8*)MapViewOfFile(data.mapping.get(), FILE_MAP_READ, 0, start, sz);
	VERIFY3(ptr, "cannot create file mapping on file", fname);

	string512 temp;
	xr_sprintf(temp, sizeof(temp), "%s:%s", *data.archive_path, fname);

#ifdef FS_DEBUG
    register_file_mapping(ptr, sz, temp);
#endif // DEBUG

	u32 ptr_offs = desc.ptr - start;
	if (desc.size_real == desc.size_compressed)
	{
		R = xr_new<CPackReader>(ptr, ptr + ptr_offs, desc.size_real);
		return;
	}

	// Compressed
	u8* dest = xr_alloc<u8>(desc.size_real);
	rtc_decompress(dest, desc.size_real, ptr + ptr_offs, desc.size_compressed);
	R = xr_new<CTempReader>(dest, desc.size_real, 0);
	UnmapViewOfFile(ptr);

#ifdef FS_DEBUG
    unregister_file_mapping(ptr, sz);
#endif // DEBUG
}

void CLocatorAPI::file_from_archive(CStreamReader*& R, LPCSTR fname, const file_open_data& data)
{
	const file& desc = data.desc;
	R_ASSERT2(
		desc.size_compressed == desc.size_real,
		make_string(
			"cannot use stream reading for compressed data %s, do not compress data to be streamed",
			fname
		)
	);

	R = xr_new<CStreamReader>();
	R->construct(
		data.mapping,
		desc.ptr,
		desc.size_compressed,
		data.archive_size,
		BIG_FILE_READER_WINDOW_SIZE
	);
}

void CLocatorAPI::copy_file_to_build(IWriter* W, IReader* r)
{
	W->w(r->pointer(), r->length());
}

void CLocatorAPI::copy_file_to_build(IWriter* W, CStreamReader* r)
{
	u32 buffer_size = r->length();
	u8* buffer = xr_alloc<u8>(buffer_size);
	r->r(buffer, buffer_size);
	W->w(buffer, buffer_size);
	xr_free(buffer);
	r->seek(0);
}

template <typename T>
void CLocatorAPI::copy_file_to_build(T*& r, LPCSTR source_name)
{
	string_path cpy_name;
	string_path e_cpy_name;
	FS_Path* P;
	//if (!(source_name==strstr(source_name,(P=get_path("$server_root$"))->m_Path)||
	// source_name==strstr(source_name,(P=get_path("$server_data_root$"))->m_Path)))
	// return;

	string_path fs_root;
	update_path(fs_root, "$fs_root$", "");
	LPCSTR const position = strstr(source_name, fs_root);
	if (position == source_name)
		update_path(cpy_name, "$build_copy$", source_name + xr_strlen(fs_root));
	else
		update_path(cpy_name, "$build_copy$", source_name);

	IWriter* W = w_open(cpy_name);
	if (!W)
	{
		Log("!Can't build:", source_name);
		return;
	}

	copy_file_to_build(W, r);
	w_close(W);
	set_file_age(cpy_name, get_file_age(source_name));
	if (!m_Flags.is(flEBuildCopy))
		return;

	LPCSTR ext = strext(cpy_name);
	if (!ext)
		return;

	IReader* R = 0;
	if (0 == xr_strcmp(ext, ".dds"))
	{
		P = get_path("$game_textures$");
		update_path(e_cpy_name, "$textures$", source_name + xr_strlen(P->m_Path));
		// tga
		*strext(e_cpy_name) = 0;
		xr_strcat(e_cpy_name, ".tga");
		r_close(R = r_open(e_cpy_name));
		// thm
		*strext(e_cpy_name) = 0;
		xr_strcat(e_cpy_name, ".thm");
		r_close(R = r_open(e_cpy_name));
		return;
	}

	if (0 == xr_strcmp(ext, ".ogg"))
	{
		P = get_path("$game_sounds$");
		update_path(e_cpy_name, "$sounds$", source_name + xr_strlen(P->m_Path));
		// wav
		*strext(e_cpy_name) = 0;
		xr_strcat(e_cpy_name, ".wav");
		r_close(R = r_open(e_cpy_name));
		// thm
		*strext(e_cpy_name) = 0;
		xr_strcat(e_cpy_name, ".thm");
		r_close(R = r_open(e_cpy_name));
		return;
	}

	if (0 == xr_strcmp(ext, ".object"))
	{
		xr_strcpy(e_cpy_name, sizeof(e_cpy_name), source_name);
		// object thm
		*strext(e_cpy_name) = 0;
		xr_strcat(e_cpy_name, ".thm");
		R = r_open(e_cpy_name);
		if (R) r_close(R);
	}
}

bool CLocatorAPI::check_for_file(LPCSTR path, LPCSTR _fname, string_path& fname, file_open_data& data)
{
	// correct path
	xr_strcpy(fname, _fname);
	xr_strlwr(fname);
	if (path && path[0])
		update_path(fname, path, fname);

	check_pathes();
	xrSRWLockGuard guard(m_files_lock, true);
	const file* desc = file_find_cached_unlocked(fname);
	if (!desc)
		return false;

	data.desc = *desc;
	data.desc.name = fname;
	if (desc->vfs != u32(-1))
	{
		const archive& A = m_archives[desc->vfs];
		data.mapping = A.mapping;
		data.archive_size = A.size;
		data.archive_path = A.path;
	}

	dwOpenCounter.fetch_add(1, std::memory_order_relaxed);
	return (true);
}

template <typename T>
T* CLocatorAPI::r_open_impl(LPCSTR path, LPCSTR _fname, shared_str* origin)
{
	T* R = 0;
	string_path fname;
	file_open_data data;
	LPCSTR source_name = &fname[0];

	if (!check_for_file(path, _fname, fname, data))
	{
		if (m_Flags.test(flPrintLTX))
			Log("Warning : Unable to find", _fname);
		return (0);
	}

	// OK, analyse
	if (data.desc.vfs == u32(-1))
		file_from_cache(R, fname, sizeof(fname), data.desc, source_name, origin);
	else
	{
		file_from_archive(R, fname, data);
		if (origin && *data.archive_path)
		{
			LPCSTR basename = *data.archive_path;
			for (LPCSTR cursor = basename; *cursor; ++cursor)
				if (*cursor == '\\' || *cursor == '/')
					basename = cursor + 1;
			*origin = xr_string("archive: ").append(basename).c_str();
		}
	}

#ifdef DEBUG
    if (R && m_Flags.is(flBuildCopy | flReady))
        copy_file_to_build(R, source_name);
#endif // DEBUG

	if (m_Flags.test(flDumpFileActivity))
		_register_open_file(R, fname);

	return (R);
}

CStreamReader* CLocatorAPI::rs_open(LPCSTR path, LPCSTR _fname)
{
	return (r_open_impl<CStreamReader>(path, _fname));
}

IReader* CLocatorAPI::r_open(LPCSTR path, LPCSTR _fname)
{
	return (r_open_impl<IReader>(path, _fname));
}

IReader* CLocatorAPI::r_open_config(LPCSTR name, shared_str& origin)
{
	origin = nullptr;
	return r_open_impl<IReader>(nullptr, name, &origin);
}

void CLocatorAPI::r_close(IReader*& fs)
{
	if (m_Flags.test(flDumpFileActivity))
		_unregister_open_file(fs);

	xr_delete(fs);
}

void CLocatorAPI::r_close(CStreamReader*& fs)
{
	if (m_Flags.test(flDumpFileActivity))
		_unregister_open_file(fs);

	fs->close();
}

IWriter* CLocatorAPI::w_open(LPCSTR path, LPCSTR _fname)
{
	string_path fname;
	xr_strcpy(fname, _fname);
	xr_strlwr(fname); //,".$");
	if (path && path[0]) update_path(fname, path, fname);
	CFileWriter* W = xr_new<CFileWriter>(fname, false);
#ifdef _EDITOR
    if (!W->valid()) xr_delete(W);
#endif
	return W;
}

IWriter* CLocatorAPI::w_open_ex(LPCSTR path, LPCSTR _fname)
{
	string_path fname;
	xr_strcpy(fname, _fname);
	xr_strlwr(fname); //,".$");
	if (path && path[0]) update_path(fname, path, fname);
	CFileWriter* W = xr_new<CFileWriter>(fname, true);
#ifdef _EDITOR
    if (!W->valid()) xr_delete(W);
#endif
	return W;
}

void CLocatorAPI::w_close(IWriter*& S)
{
	if (S)
	{
		R_ASSERT(S->fName.size());
		string_path fname;
		xr_strcpy(fname, sizeof(fname), S->fName.c_str());
		const bool bReg = S->finalize();
		xr_delete(S);

		if (bReg)
		{
			struct _stat st;
			if (_stat(fname, &st) == 0)
				Register(fname, 0xffffffff, 0, 0, st.st_size, st.st_size, (u32)st.st_mtime);
			else
				Msg("! Cannot register written file '%s': _stat failed with error %d", fname, errno);
		}
	}
}

bool CLocatorAPI::write_file_atomic(
	LPCSTR file_name,
	const void* prefix,
	u32 prefix_size,
	const void* data,
	u32 data_size)
{
	if (!file_name || !file_name[0] || (prefix_size && !prefix) || (data_size && !data))
		return false;

	string_path final_name;
	xr_strcpy(final_name, sizeof(final_name), file_name);
	xr_strlwr(final_name);

	constexpr LPCSTR temporary_extension = ".tmp";
	if (xr_strlen(final_name) + xr_strlen(temporary_extension) >= sizeof(string_path))
	{
		Msg("! Cannot save file atomically: path is too long: '%s'", final_name);
		return false;
	}

	string_path temporary_name;
	strconcat(sizeof(temporary_name), temporary_name, final_name, temporary_extension);
	VerifyPath(temporary_name);
	_unlink(temporary_name);

	FILE* file = nullptr;
	const errno_t open_result = fopen_s(&file, temporary_name, "wb");
	if (open_result != 0 || !file)
	{
		Msg("! Cannot create temporary file '%s': error %d", temporary_name, int(open_result));
		return false;
	}

	auto write_all = [file](const void* source, u32 size) -> bool
	{
		const u8* bytes = static_cast<const u8*>(source);
		constexpr u32 max_block_size = 16u * 1024u * 1024u;

		while (size)
		{
			const u32 block_size = size < max_block_size ? size : max_block_size;
			const size_t written = fwrite(bytes, 1, block_size, file);
			if (written != block_size)
				return false;

			bytes += block_size;
			size -= block_size;
		}

		return true;
	};

	bool write_result = true;
	if (prefix_size)
		write_result = write_all(prefix, prefix_size);
	if (write_result && data_size)
		write_result = write_all(data, data_size);

	if (write_result && fflush(file) != 0)
		write_result = false;

	const int close_result = fclose(file);
	file = nullptr;
	if (close_result != 0)
		write_result = false;

	if (!write_result)
	{
		Msg("! Cannot write temporary file '%s': error %d", temporary_name, errno);
		_unlink(temporary_name);
		return false;
	}

	if (!MoveFileExA(temporary_name, final_name, MOVEFILE_REPLACE_EXISTING))
	{
		const DWORD error = GetLastError();
		Msg("! Cannot commit temporary file '%s' to '%s': Win32 error %lu", temporary_name, final_name, error);
		_unlink(temporary_name);
		return false;
	}

	struct _stat st;
	if (_stat(final_name, &st) == 0)
	{
		Register(final_name, 0xffffffff, 0, 0, st.st_size, st.st_size, (u32)st.st_mtime);
	}
	else
	{
		const u64 total_size_64 = u64(prefix_size) + u64(data_size);
		const u32 total_size = total_size_64 > u64(u32(-1)) ? u32(-1) : u32(total_size_64);
		Msg("! Saved file '%s', but _stat failed with error %d; registering known size", final_name, errno);
		Register(final_name, 0xffffffff, 0, 0, total_size, total_size, 0);
	}

	return true;
}

void CLocatorAPI::clear_file_lookup_cache_unlocked()
{
	m_file_lookup_cache.clear();
	m_file_negative_cache.clear();
}

void CLocatorAPI::erase_negative_file_lookup_unlocked(LPCSTR fname)
{
	if (!fname || !fname[0])
		return;

	m_file_negative_cache.erase(shared_str(fname));
}

const CLocatorAPI::file* CLocatorAPI::file_find_cached_unlocked(LPCSTR fname)
{
	if (!fname || !fname[0])
		return nullptr;

	const bool cache_enabled = m_Flags.test(flReady);
	shared_str cache_key;
	if (cache_enabled)
	{
		cache_key = fname;
		xrSRWLockGuard guard(m_file_lookup_cache_lock, true);
		const auto positive = m_file_lookup_cache.find(cache_key);
		if (positive != m_file_lookup_cache.end())
			return positive->second;
		if (m_file_negative_cache.find(cache_key) != m_file_negative_cache.end())
			return nullptr;
	}

	file desc_f;
	desc_f.name = fname;
	const files_it found = m_files.find(desc_f);
	const file* result = found != m_files.end() ? &*found : nullptr;

	if (cache_enabled)
	{
		xrSRWLockGuard guard(m_file_lookup_cache_lock);
		if (result)
		{
			m_file_lookup_cache[cache_key] = result;
		}
		else if (m_file_negative_cache.size() < 16384)
		{
			m_file_negative_cache.insert(cache_key);
		}
	}

	return result;
}

CLocatorAPI::files_it CLocatorAPI::file_find_it_unlocked(LPCSTR fname)
{
	file desc;
	desc.name = fname;
	return m_files.find(desc);
}

BOOL CLocatorAPI::dir_delete(LPCSTR path, LPCSTR nm, BOOL remove_files)
{
	string_path fpath;
	if (path && path[0]) update_path(fpath, path, nm);
	else xr_strcpy(fpath, sizeof(fpath), nm);

	xrSRWLockGuard guard(m_files_lock);
	clear_file_lookup_cache_unlocked();
	xr_vector<files_it> folders;
	// remove files
	files_it I = file_find_it_unlocked(fpath);
	if (I != m_files.end())
	{
		size_t base_len = xr_strlen(fpath);
		for (; I != m_files.end();)
		{
			files_it cur_item = I;
			const file& entry = *cur_item;
			I = cur_item;
			I++;
			if (0 != strncmp(entry.name, fpath, base_len)) break; // end of list
			const char* end_symbol = entry.name + xr_strlen(entry.name) - 1;
			if ((*end_symbol) != '\\')
			{
				// const char* entry_begin = entry.name+base_len;
				if (!remove_files) return FALSE;
				unlink(entry.name);
				char* str = LPSTR(entry.name);
				m_files.erase(cur_item);
				xr_free(str);
			}
			else
			{
				folders.push_back(cur_item);
			}
		}
	}
	// remove subfolders before their parents
	for (auto it = folders.rbegin(); it != folders.rend(); ++it)
	{
		char* name = LPSTR((*it)->name);
		_rmdir(name);
		m_files.erase(*it);
		xr_free(name);
	}
	return TRUE;
}

void CLocatorAPI::file_delete(LPCSTR path, LPCSTR nm)
{
	string_path fname;
	if (path && path[0]) update_path(fname, path, nm);
	else xr_strcpy(fname, sizeof(fname), nm);

	xrSRWLockGuard guard(m_files_lock);
	clear_file_lookup_cache_unlocked();
	const files_it I = file_find_it_unlocked(fname);
	if (I != m_files.end())
	{
		// remove file
		unlink(I->name);
		char* str = LPSTR(I->name);
		m_files.erase(I);
		xr_free(str);
	}
}

void CLocatorAPI::file_copy(LPCSTR src, LPCSTR dest)
{
	if (exist(src))
	{
		IReader* S = r_open(src);
		if (S)
		{
			IWriter* D = w_open(dest);
			if (D)
			{
				D->w(S->pointer(), S->length());
				w_close(D);
			}
			r_close(S);
		}
	}
}

void CLocatorAPI::file_rename(LPCSTR src, LPCSTR dest, bool bOwerwrite)
{
	xrSRWLockGuard guard(m_files_lock);
	clear_file_lookup_cache_unlocked();
	files_it S = file_find_it_unlocked(src);
	if (S != m_files.end())
	{
		files_it D = file_find_it_unlocked(dest);
		if (D == S) return;
		if (D != m_files.end())
		{
			if (!bOwerwrite) return;
			unlink(D->name);
			char* str = LPSTR(D->name);
			m_files.erase(D);
			xr_free(str);
		}

		file new_desc = *S;
		// remove existing item
		char* str = LPSTR(S->name);
		m_files.erase(S);
		xr_free(str);
		// insert updated item
		new_desc.name = xr_strlwr(xr_strdup(dest));
		m_files.insert(new_desc);

		// physically rename file
		VerifyPath(dest);
		rename(src, dest);
	}
}

int CLocatorAPI::file_length(LPCSTR src)
{
	xrSRWLockGuard guard(m_files_lock, true);
	files_it I = file_find_it_unlocked(src);
	return (I != m_files.end()) ? I->size_real : -1;
}

bool CLocatorAPI::path_exist(LPCSTR path)
{
	PathPairIt P = pathes.find(path);
	return (P != pathes.end());
}

FS_Path* CLocatorAPI::append_path(LPCSTR path_alias, LPCSTR root, LPCSTR add, BOOL recursive)
{
	VERIFY(root/**&&root[0]/**/);
	VERIFY(false == path_exist(path_alias));
	FS_Path* P = xr_new<FS_Path>(root, add, LPCSTR(0), LPCSTR(0), 0);
	Recurse(P->m_Path, recursive);
	pathes.insert(mk_pair(xr_strdup(path_alias), P));
	return P;
}

FS_Path* CLocatorAPI::get_path(LPCSTR path)
{
	PathPairIt P = pathes.find(path);
	R_ASSERT2(P != pathes.end(), path);
	return P->second;
}

LPCSTR CLocatorAPI::update_path(string_path& dest, LPCSTR initial, LPCSTR src)
{
	return get_path(initial)->_update(dest, src);
}

/*
void CLocatorAPI::update_path(xr_string& dest, LPCSTR initial, LPCSTR src)
{
return get_path(initial)->_update(dest,src);
}*/

u32 CLocatorAPI::get_file_age(LPCSTR nm)
{
	// проверить нужно ли пересканировать пути
	check_pathes();

	xrSRWLockGuard guard(m_files_lock, true);
	files_it I = file_find_it_unlocked(nm);
	return (I != m_files.end()) ? I->modif : u32(-1);
}

void CLocatorAPI::set_file_age(LPCSTR nm, u32 age)
{
	// проверить нужно ли пересканировать пути
	check_pathes();

	// set file
	_utimbuf tm;
	tm.actime = age;
	tm.modtime = age;
	int res = _utime(nm, &tm);
	if (0 != res)
	{
		Msg("!Can't set file age: '%s'. Error: '%s'", nm, _sys_errlist[errno]);
	}
	else
	{
		// update record
		xrSRWLockGuard guard(m_files_lock);
		files_it I = file_find_it_unlocked(nm);
		if (I != m_files.end())
		{
			file& F = (file&)*I;
			F.modif = age;
		}
	}
}

void CLocatorAPI::rescan_path(LPCSTR full_path, BOOL bRecurse)
{
	const u64 scan_started = CPU::QPC();
	size_t removed_count = 0;
	{
		xrSRWLockGuard guard(m_files_lock);
		clear_file_lookup_cache_unlocked();

		file desc;
		desc.name = full_path;
		files_it I = m_files.lower_bound(desc);
		size_t base_len = xr_strlen(full_path);
		for (; I != m_files.end();)
		{
			files_it cur_item = I++;
			const file& entry = *cur_item;
			if (0 != strncmp(entry.name, full_path, base_len)) break; // end of list
			if (entry.vfs != 0xFFFFFFFF) continue;
			const char* entry_begin = entry.name + base_len;
			if (!bRecurse && strstr(entry_begin, "\\")) continue;

			char* str = LPSTR(entry.name);
			m_files.erase(cur_item);
			xr_free(str);
			++removed_count;
		}
	}

	Recurse(full_path, bRecurse);

	const u64 elapsed_ticks = CPU::QPC() - scan_started;
	if (CPU::qpc_freq && elapsed_ticks >= CPU::qpc_freq / 20u)
	{
		const double elapsed_ms = 1000.0 * static_cast<double>(elapsed_ticks) /
			static_cast<double>(CPU::qpc_freq);
		Msg("! FS rescan hitch: '%s' took %.2f ms, removed %zu cached entries", full_path, elapsed_ms, removed_count);
	}
}

void CLocatorAPI::rescan_pathes()
{
	m_Flags.set(flNeedRescan, FALSE);
	for (PathPairIt p_it = pathes.begin(); p_it != pathes.end(); p_it++)
	{
		FS_Path* P = p_it->second;
		if (P->m_Flags.is(FS_Path::flNeedRescan))
		{
			rescan_path(P->m_Path, P->m_Flags.is(FS_Path::flRecurse));
			P->m_Flags.set(FS_Path::flNeedRescan, FALSE);
		}
	}
}

void CLocatorAPI::lock_rescan()
{
	m_iLockRescan++;
}

void CLocatorAPI::unlock_rescan()
{
	m_iLockRescan--;
	VERIFY(m_iLockRescan >= 0);
	if ((0 == m_iLockRescan) && m_Flags.is(flNeedRescan))
		rescan_pathes();
}

void CLocatorAPI::check_pathes()
{
	if (m_Flags.is(flNeedRescan) && (0 == m_iLockRescan))
	{
		lock_rescan();
		rescan_pathes();
		unlock_rescan();
	}
}

BOOL CLocatorAPI::can_write_to_folder(LPCSTR path)
{
	if (path && path[0])
	{
		string_path temp;
		LPCSTR fn = "$!#%TEMP%#!$.$$$";
		strconcat(sizeof(temp), temp, path, path[xr_strlen(path) - 1] != '\\' ? "\\" : "", fn);
		FILE* hf = fopen(temp, "wb");
		if (hf == 0) return FALSE;
		else
		{
			fclose(hf);
			unlink(temp);
			return TRUE;
		}
	}
	else
	{
		return FALSE;
	}
}

BOOL CLocatorAPI::can_write_to_alias(LPCSTR path)
{
	string_path temp;
	update_path(temp, path, "");
	return can_write_to_folder(temp);
}

BOOL CLocatorAPI::can_modify_file(LPCSTR fname)
{
	FILE* hf = fopen(fname, "r+b");
	if (hf)
	{
		fclose(hf);
		return TRUE;
	}
	else
	{
		return FALSE;
	}
}

BOOL CLocatorAPI::can_modify_file(LPCSTR path, LPCSTR name)
{
	string_path temp;
	update_path(temp, path, name);
	return can_modify_file(temp);
}
