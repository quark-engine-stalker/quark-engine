// LocatorAPI.h: interface for the CLocatorAPI class.
//
//////////////////////////////////////////////////////////////////////

#ifndef LocatorAPIH
#define LocatorAPIH
#pragma once

#pragma warning(push)
#pragma warning(disable:4995)
#include <io.h>
#pragma warning(pop)

#include "LocatorAPI_defs.h"
#include <memory>

class XRCORE_API CStreamReader;

class XRCORE_API CLocatorAPI
{
	friend class FS_Path;
public:
	struct file
	{
		LPCSTR name; // low-case name
		u32 vfs; // 0xffffffff - standart file
		u32 crc; // contents CRC
		u32 ptr; // pointer inside vfs
		u32 size_real; //
		u32 size_compressed; // if (size_real==size_compressed) - uncompressed
		u32 modif; // for editor
	};

	struct archive
	{
		shared_str path;
		void* hSrcFile;
		std::shared_ptr<void> mapping;
		u32 size;
		CInifile* header;
		u32 vfs_idx;

		archive() : hSrcFile(NULL), size(0), header(NULL), vfs_idx(u32(-1))
		{
		}

		void open();
		void close();
	};

	DEFINE_VECTOR(archive, archives_vec, archives_it);
	archives_vec m_archives;
	void LoadArchive(archive& A, LPCSTR entrypoint = NULL);

private:
	struct file_pred
	{
		IC bool operator()(const file& x, const file& y) const
		{
			return xr_strcmp(x.name, y.name) < 0;
		}
	};

	DEFINE_MAP_PRED(LPCSTR, FS_Path*, PathMap, PathPairIt, pred_str);
	PathMap pathes;

	DEFINE_SET_PRED(file, files_set, files_it, file_pred);

	DEFINE_VECTOR(_finddata_t, FFVec, FFIt);

	// Only alive while fsgame.ltx aliases are initialized. Runtime rescans
	// always enumerate the filesystem afresh.
	struct StartupScanCache;
	StartupScanCache* m_startup_scan_cache = nullptr;

	int m_iLockRescan;
	void check_pathes();

	files_set m_files;
	xrSRWLock m_files_lock;

	// Runtime filename lookup cache. m_files remains the source of truth; these
	// tables only memoize set-element addresses. Take the index lock before the cache lock.
	xr_unordered_flat_map<shared_str, const file*> m_file_lookup_cache;
	xr_unordered_flat_set<shared_str> m_file_negative_cache;
	xrSRWLock m_file_lookup_cache_lock;
	void clear_file_lookup_cache_unlocked();
	void erase_negative_file_lookup_unlocked(LPCSTR name);
	const file* file_find_cached_unlocked(LPCSTR name);

	xrCriticalSection m_auth_lock;
	u64 m_auth_code;

	void Register(LPCSTR name, u32 vfs, u32 crc, u32 ptr, u32 size_real, u32 size_compressed, u32 modif);
	void register_file_unlocked(LPCSTR name, u32 vfs, u32 crc, u32 ptr, u32 size_real, u32 size_compressed, u32 modif);
	void load_archive_unlocked(archive& A, LPCSTR entrypoint);
	void ProcessArchive(LPCSTR path);
	void ProcessOne(LPCSTR path, const _finddata_t& entry, BOOL recurse);
	bool Recurse(LPCSTR path, BOOL recurse);

	files_it file_find_it_unlocked(LPCSTR n);
public:
	enum
	{
		flNeedRescan = (1 << 0),
		flBuildCopy = (1 << 1),
		flReady = (1 << 2),
		flEBuildCopy = (1 << 3),
		flEventNotificator = (1 << 4),
		flTargetFolderOnly = (1 << 5),
		flCacheFiles = (1 << 6),
		flScanAppRoot = (1 << 7),
		flNeedCheck = (1 << 8),
		flDumpFileActivity = (1 << 9),
		flPrintLTX = (1 << 10),
	};

	Flags32 m_Flags;
	u32 dwAllocGranularity;
	xr_atomic_u32 dwOpenCounter{0};

private:
	void check_cached_files(LPSTR fname, const u32& fname_size, const file& desc, LPCSTR& source_name);

	void file_from_cache_impl(IReader*& R, LPSTR fname, const file& desc, shared_str* origin);
	void file_from_cache_impl(CStreamReader*& R, LPSTR fname, const file& desc, shared_str* origin);
	template <typename T>
	void file_from_cache(T*& R, LPSTR fname, const u32& fname_size, const file& desc, LPCSTR& source_name, shared_str* origin);

	struct file_open_data
	{
		file desc;
		std::shared_ptr<void> mapping;
		shared_str archive_path;
		u32 archive_size = 0;
	};

	void file_from_archive(IReader*& R, LPCSTR fname, const file_open_data& data);
	void file_from_archive(CStreamReader*& R, LPCSTR fname, const file_open_data& data);

	void copy_file_to_build(IWriter* W, IReader* r);
	void copy_file_to_build(IWriter* W, CStreamReader* r);
	template <typename T>
	void copy_file_to_build(T*& R, LPCSTR source_name);

	bool check_for_file(LPCSTR path, LPCSTR _fname, string_path& fname, file_open_data& data);

	template <typename T>
	IC T* r_open_impl(LPCSTR path, LPCSTR _fname, shared_str* origin = nullptr);

private:
	void setup_fs_path(LPCSTR fs_name, string_path& fs_path);
	void setup_fs_path(LPCSTR fs_name);
	IReader* setup_fs_ltx(LPCSTR fs_name);

public:
	CLocatorAPI();
	~CLocatorAPI();
	void _initialize(u32 flags, LPCSTR target_folder = 0, LPCSTR fs_name = 0);
	void _destroy();

	CStreamReader* rs_open(LPCSTR initial, LPCSTR N);
	IReader* r_open(LPCSTR initial, LPCSTR N);
	IC IReader* r_open(LPCSTR N) { return r_open(0, N); }
	// Optional diagnostic label for the mod or archive that supplied an LTX.
	IReader* r_open_config(LPCSTR name, shared_str& origin);
	void r_close(IReader*& S);
	void r_close(CStreamReader*& fs);

	IWriter* w_open(LPCSTR initial, LPCSTR N);
	IC IWriter* w_open(LPCSTR N) { return w_open(0, N); }
	IWriter* w_open_ex(LPCSTR initial, LPCSTR N);
	IC IWriter* w_open_ex(LPCSTR N) { return w_open_ex(0, N); }
	void w_close(IWriter*& S);
	bool write_file_atomic(LPCSTR file_name, const void* prefix, u32 prefix_size, const void* data, u32 data_size);

	// Legacy script metadata is borrowed until the next index mutation.
	const file* exist(LPCSTR N);
	const file* exist(LPCSTR path, LPCSTR name);
	const file* exist(string_path& fn, LPCSTR path, LPCSTR name);
	const file* exist(string_path& fn, LPCSTR path, LPCSTR name, LPCSTR ext);

	BOOL can_write_to_folder(LPCSTR path);
	BOOL can_write_to_alias(LPCSTR path);
	BOOL can_modify_file(LPCSTR fname);
	BOOL can_modify_file(LPCSTR path, LPCSTR name);

	BOOL dir_delete(LPCSTR path, LPCSTR nm, BOOL remove_files);
	BOOL dir_delete(LPCSTR full_path, BOOL remove_files) { return dir_delete(0, full_path, remove_files); }
	void file_delete(LPCSTR path, LPCSTR nm);
	void file_delete(LPCSTR full_path) { file_delete(0, full_path); }
	void file_copy(LPCSTR src, LPCSTR dest);
	void file_rename(LPCSTR src, LPCSTR dest, bool bOwerwrite = true);
	int file_length(LPCSTR src);

	u32 get_file_age(LPCSTR nm);
	void set_file_age(LPCSTR nm, u32 age);

	xr_vector<LPSTR>* file_list_open(LPCSTR initial, LPCSTR folder, u32 flags = FS_ListFiles);
	xr_vector<LPSTR>* file_list_open(LPCSTR path, u32 flags = FS_ListFiles);
	void file_list_close(xr_vector<LPSTR>*& lst);

	bool path_exist(LPCSTR path);
	FS_Path* get_path(LPCSTR path);
	FS_Path* append_path(LPCSTR path_alias, LPCSTR root, LPCSTR add, BOOL recursive);
	LPCSTR update_path(string_path& dest, LPCSTR initial, LPCSTR src);

	int file_list(FS_FileSet& dest, LPCSTR path, u32 flags = FS_ListFiles, LPCSTR mask = 0);

	bool load_all_unloaded_archives();
	void unload_archive(archive& A);

	void auth_generate(xr_vector<shared_str>& ignore, xr_vector<shared_str>& important);
	u64 auth_get();
	void auth_runtime(void*);

	void rescan_path(LPCSTR full_path, BOOL bRecurse);
	// editor functions
	void rescan_pathes();
	void lock_rescan();
	void unlock_rescan();
};

extern XRCORE_API CLocatorAPI* xr_FS;
#define FS (*xr_FS)

#endif // LocatorAPIH
