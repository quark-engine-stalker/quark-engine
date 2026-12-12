#include "stdafx.h"
#pragma hdrstop

#include "fs_internal.h"

#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <algorithm>
#include <sstream>
#include "mezz_stringbuffer.h"
#include "adaptive_memory_policy.h"

XRCORE_API CInifile const* pSettings = NULL;
XRCORE_API CInifile const* pSettingsAuth = NULL;

BOOL print_dltx_warnings = FALSE;

static LPCSTR ltx_basename(LPCSTR path)
{
	LPCSTR name = path;
	for (LPCSTR cursor = path; *cursor; ++cursor)
		if (*cursor == '\\' || *cursor == '/')
			name = cursor + 1;
	return name;
}

static shared_str ltx_source(LPCSTR name, const shared_str& origin)
{
	name = ltx_basename(name);
	if (!*name)
		return {};
	if (!origin)
		return shared_str(name);
	return shared_str(xr_string(name).append(" (").append(*origin).append(")").c_str());
}

CInifile* CInifile::Create(const char* szFileName, BOOL ReadOnly)
{
	return xr_new<CInifile>(szFileName, ReadOnly);
}

void CInifile::Destroy(CInifile* ini)
{
	xr_delete(ini);
}

bool sect_pred(const CInifile::Sect& x, LPCSTR val) noexcept
{
	return xr_strcmp(x.Name, val) < 0;
};

//------------------------------------------------------------------------------
//Тело функций Inifile
//------------------------------------------------------------------------------
static BOOL parse_ltx_text(LPSTR dest, LPCSTR src, BOOL bInsideSTR)
{
	if (src)
	{
		while (*src)
		{
			if (isspace((u8)*src))
			{
				if (bInsideSTR)
				{
					*dest++ = *src++;
					continue;
				}
				while (*src && isspace((u8)*src))
				{
					++src;
				}
				continue;
			}
			else if (*src == '"')
			{
				bInsideSTR = !bInsideSTR;
			}
			*dest++ = *src++;
		}
	}
	*dest = 0;
	return bInsideSTR;
}

XRCORE_API BOOL _parse(LPSTR dest, LPCSTR src)
{
	return parse_ltx_text(dest, src, FALSE);
}

static BOOL append_ltx_text(xr_string& dest, LPCSTR src, BOOL inside_quotes = FALSE)
{
	if (!src)
		return inside_quotes;

	const size_t offset = dest.size();
	const size_t source_size = strlen(src);
	dest.resize(offset + source_size + 1);
	char* appended = dest.data() + offset;
	inside_quotes = parse_ltx_text(appended, src, inside_quotes);
	dest.resize(offset + strlen(appended));
	return inside_quotes;
}

XRCORE_API void _decorate(LPSTR dest, LPCSTR src)
{
	if (src)
	{
		BOOL bInsideSTR = false;
		while (*src)
		{
			if (*src == ',')
			{
				if (bInsideSTR) { *dest++ = *src++; }
				else
				{
					*dest++ = *src++;
					*dest++ = ' ';
				}
				continue;
			}
			else if (*src == '"')
			{
				bInsideSTR = !bInsideSTR;
			}
			*dest++ = *src++;
		}
	}
	*dest = 0;
}

//------------------------------------------------------------------------------

BOOL CInifile::Sect::line_exist(LPCSTR L, LPCSTR* val)
{
	auto A = std::lower_bound(Data.begin(), Data.end(), L, item_comparator());
	if (A != Data.end() && xr_strcmp(*A->first, L) == 0)
	{
		if (val) *val = *A->second;
		return TRUE;
	}
	return FALSE;
}

// Initialize the static cache member
BOOL dltx_use_cache = TRUE;
xr_unordered_flat_map<xr_string, CInifile::CachedIniData> CInifile::CachedData;
size_t CInifile::CachedDataBytes = 0;
u64 CInifile::CachedDataClock = 0;
xrCriticalSection CInifile::CacheCS;

namespace
{
// Scripts open about 800 inis on every save load, system.ltx among them. An entry shares its strings with the
// live inifiles while the estimate below counts them in full, so the real cost is well under these numbers.
size_t dltx_cache_budget_bytes()
{
	static const xr_memory_policy::tier mode = xr_memory_policy::query().mode;
	return size_t(mode >= xr_memory_policy::tier::performance ? 512u : mode == xr_memory_policy::tier::balanced ? 128u : 32u) * 1024u * 1024u;
}

size_t dltx_cache_max_entry_bytes()
{
	return dltx_cache_budget_bytes() / 2u;
}

size_t estimate_ini_root_bytes(const CInifile::Root& root)
{
	// This intentionally overestimates shared_str payloads instead of building a
	// temporary uniqueness set: cache admission must not create another large
	// allocation at the exact point where DLTX loading is at its memory peak.
	size_t bytes = root.capacity() * sizeof(CInifile::Sect);
	for (const CInifile::Sect& section : root)
	{
		bytes += section.Data.capacity() * sizeof(CInifile::Item);
		bytes += section.Name.size() + 1u;
		for (const CInifile::Item& item : section.Data)
			bytes += item.first.size() + item.second.size() + item.filename.size() + 3u;
	}
	return bytes;
}
}

namespace
{
constexpr u32 kIniSectionLookupThreshold = 8;
constexpr u32 kIniLineLookupThreshold = 8;
}

// Same crc32 as str_container::dock, so a view hashes like the interned name.
CInifile::name_view::name_view(LPCSTR s) : str(s), length(s ? xr_strlen(s) : 0), crc(s ? crc32(s, length) : 0)
{
}

void CInifile::RebuildLineLookup(u32 section_index)
{
	VERIFY(section_index < DATA.size());
	if (m_LineLookup.size() != DATA.size())
		m_LineLookup.resize(DATA.size());

	auto& line_lookup = m_LineLookup[section_index];
	line_lookup.clear();
	const Sect& section = DATA[section_index];
	if (section.Data.size() < kIniLineLookupThreshold)
		return;

	line_lookup.reserve(section.Data.size());
	for (u32 line_index = 0; line_index < section.Data.size(); ++line_index)
	{
		const Item& item = section.Data[line_index];
		if (*item.first)
			line_lookup.emplace(item.first, line_index);
	}
}

void CInifile::RebuildLookupCaches()
{
	m_SectionLookup.clear();
	m_LineLookup.clear();
	m_LineLookup.resize(DATA.size());

	if (DATA.size() >= kIniSectionLookupThreshold)
	{
		m_SectionLookup.reserve(DATA.size());
		for (u32 section_index = 0; section_index < DATA.size(); ++section_index)
			m_SectionLookup.emplace(DATA[section_index].Name, section_index);
	}

	for (u32 section_index = 0; section_index < DATA.size(); ++section_index)
		RebuildLineLookup(section_index);
}

void CInifile::InvalidateCache(LPCSTR path) {
	if (path)
	{
		if (path[0])
		{
			xr_string FileName(path);
			toLowerCase(FileName);
			xrCriticalSectionGuard g(CacheCS);
			auto it = CachedData.find(FileName);
			if (it != CachedData.end())
			{
				CachedDataBytes -= _min(CachedDataBytes, it->second.approx_bytes);
				CachedData.erase(it);
			}
		}
	}
	else
	{
		xrCriticalSectionGuard g(CacheCS);
		CachedData.clear();
		CachedData.rehash(0);
		CachedDataBytes = 0;
		CachedDataClock = 0;
	}
};

void CInifile::InsertIntoDATA(xr_unordered_flat_map<shared_str, Items>& FinalData)
{
	DATA.reserve(FinalData.size());
	for (auto& SectPair : FinalData)
	{
		Sect section;
		section.Name = SectPair.first;
		section.Data = std::move(SectPair.second);
		const auto source = SectionToFilename.find(SectPair.first);
		if (source != SectionToFilename.end())
			section.Source = std::move(source->second);
		DATA.push_back(std::move(section));
	}
	std::sort(DATA.begin(), DATA.end(), [](const Sect& a, const Sect& b)
	{
		return xr_strcmp(a.Name, b.Name) < 0;
	});
}

CInifile::CInifile(IReader* F, LPCSTR path
#ifndef _EDITOR
                   , allow_include_func_t allow_include_func
#endif
)
{
	m_file_name[0] = 0;
	m_flags.zero();
	m_flags.set(eSaveAtEnd, FALSE);
	m_flags.set(eReadOnly, TRUE);
	m_flags.set(eOverrideNames, FALSE);
	Load(F, path, {}
#ifndef _EDITOR
	     , allow_include_func
#endif
	);
}

CInifile::CInifile(LPCSTR szFileName,
                   BOOL ReadOnly,
                   BOOL bLoad,
                   BOOL SaveAtEnd,
                   u32 sect_count
#ifndef _EDITOR
                   , allow_include_func_t allow_include_func
#endif
)

{
	if (szFileName && strstr(szFileName, "system"))
		Msg("-----loading %s", szFileName);

	m_file_name[0] = 0;
	m_flags.zero();
	if (szFileName)
		xr_strcpy(m_file_name, sizeof(m_file_name), szFileName);

	m_flags.set(eSaveAtEnd, SaveAtEnd);
	m_flags.set(eReadOnly, ReadOnly);

	if (bLoad)
	{
		// Find in cache and use it, skip initiating IReader
		if (dltx_use_cache && IsValidFileNameForCache())
		{
			xr_string FileName(m_file_name);
			toLowerCase(FileName);

			xrCriticalSectionGuard g(CacheCS);
			auto CachedDataIt = CachedData.find(FileName);
			if (CachedDataIt != CachedData.end())
			{
				if (print_dltx_warnings)
					Msg("[DLTX] [%s] Found data in cache", m_file_name);
				CachedDataIt->second.last_use = ++CachedDataClock;
				DATA = CachedDataIt->second.data;
				RebuildLookupCaches();
				return;
			}
		}

		string_path path, folder;
		_splitpath(m_file_name, path, folder, 0, 0);
		xr_strcat(path, sizeof(path), folder);
		shared_str origin;
		IReader* R = FS.r_open_config(szFileName, origin);
		if (R)
		{
			if (sect_count)
				DATA.reserve(sect_count);
			Load(R, path, origin
#ifndef _EDITOR
			     , allow_include_func
#endif
			);
			FS.r_close(R);
		}
	}
}

CInifile::~CInifile()
{
	if (!m_flags.test(eReadOnly) && m_flags.test(eSaveAtEnd))
	{
		if (!save_as())
			Log("!Can't save inifile:", m_file_name);
	}
}

void CInifile::insert_item(Sect* tgt, Item& I)
{
	// demonized
	// DLTX: add or remove item from the section parameter if it has a structure of "name = item1, item2, item3, ..."
	// >name = item will add item to the list
	// <name = item will remove item from the list
	if (*I.first)
	{
		ModifyListType op = static_cast<ModifyListType>(I.first.c_str()[0]);
		if (op == ModifyListType::Insert || op == ModifyListType::Remove)
		{
			// push_back then back because vector must be created first if it doesn't exist via []
			OverrideModifyListData[tgt->Name].push_back(I);
			OverrideModifyListData[tgt->Name].back().insertionIndex = OverrideModifyListData[tgt->Name].size();
			return;
		}
	}

	// Just push back items, will be filtered later
	I.insertionIndex = tgt->Data.size();
	tgt->Data.push_back(I);
}

static bool is_empty_line_now(const IReader* reader)
{
	return reader->tell() >= 4 && memcmp(static_cast<const char*>(reader->pointer()) - 4, "\r\n\r\n", 4) == 0;
}

static void trim_ltx_text(char* text)
{
	_TrimLeft(text);
	if (*text)
		_TrimRight(text);
}

// Helper function for efficient single-pass string trimming during read
static inline void TrimStringInPlace(xr_string& str)
{
	// Skip leading whitespace
	size_t start = 0;
	while (start < str.length() && isspace((u8)str[start]))
		++start;
	
	// Skip trailing whitespace
	size_t end = str.length();
	while (end > start && isspace((u8)str[end - 1]))
		--end;
	
	if (start > 0 || end < str.length())
	{
		str = str.substr(start, end - start);
	}
}

static void MergeParentSet(RStringVec* ParentsBase, RStringVec* ParentsOverride, bool bIncludeRemovers)
{
	// Optimized parent set merging using std::remove_if for O(n) complexity
	for (const auto& CurrentParentStr : *ParentsOverride)
	{
		const char* CurrentParent = CurrentParentStr.c_str();
		char first_char = *CurrentParent;
		bool bIsParentRemoval = (first_char == '!');

		// Build the opposite marker string more efficiently
		xr_string StaleParentString;
		StaleParentString.reserve(xr_strlen(CurrentParent) + 1);
		StaleParentString += (bIsParentRemoval ? "" : "!");
		StaleParentString += (CurrentParent + (bIsParentRemoval ? 1 : 0));

		// Use single-pass remove_if instead of reverse iteration with erase
		auto new_end = std::remove_if(ParentsBase->begin(), ParentsBase->end(),
			[&StaleParentString](const shared_str& item) {
				return xr_strcmp(item, StaleParentString.c_str()) == 0;
			});
		ParentsBase->erase(new_end, ParentsBase->end());

		// Insert new parent if not a remover or if including removers
		if (bIncludeRemovers || !bIsParentRemoval)
		{
			ParentsBase->push_back(CurrentParentStr);
		}
	}
};

void CInifile::loadFile(
		const string_path _fn,
		const string_path inc_path,
		const string_path name,
		string_path currentFileName,
		int depth
	#ifndef _EDITOR
		, allow_include_func_t allow_include_func
	#endif
	)
{
#ifndef _EDITOR
	if (!allow_include_func || allow_include_func(_fn))
#endif
	{
		shared_str origin;
		IReader* I = FS.r_open_config(_fn, origin);
		R_ASSERT3(I, "Can't find include file:", name);

		strcpy(currentFileName, name);

		LTXLoad(
			I,
			inc_path,
			false,
			currentFileName,
			origin,
			depth
#ifndef _EDITOR
			, allow_include_func
#endif
		);

		FS.r_close(I);
	}
};

void CInifile::StashCurrentSection(
		Sect*& CurrentBase,
		Sect*& CurrentOverride,
		LPCSTR source
	)
{
	// Store base section if exists
	if (CurrentBase)
	{
		auto SectIt = BaseData.find(CurrentBase->Name);
		if (SectIt != BaseData.end() && SectIt->first.equal(CurrentBase->Name))
		{
			Debug.fatal(DEBUG_INFO, "[DLTX] Duplicate section '%s' wasn't marked as an override.\n\nOverride section by prefixing it with '!' (![%s]) or give it a unique name.\n\nCheck this file and its DLTX mods:\n\"%s\",\nfile with section \"%s\",\nfile with duplicate \"%s\"", *CurrentBase->Name, *CurrentBase->Name, m_file_name, SectionToFilename[CurrentBase->Name].c_str(), source);
		}
		else
		{
			BaseData.emplace(CurrentBase->Name, *CurrentBase);
			SectionToFilename[CurrentBase->Name] = source;
		}
		xr_delete(CurrentBase);
	}

	// Store override section if exists
	if (CurrentOverride)
	{
		auto SectIt = OverrideData.find(CurrentOverride->Name);
		if (SectIt != OverrideData.end() && SectIt->first.equal(CurrentOverride->Name))
		{
			// Overwrite existing override data
			for (Item& CurrentItem : CurrentOverride->Data)
			{
				insert_item(&SectIt->second, CurrentItem);
			}

			OverrideToFilename[SectIt->first].insert(source);
		}
		else
		{
			OverrideData.emplace(CurrentOverride->Name, *CurrentOverride);
			OverrideToFilename[CurrentOverride->Name].insert(source);
		}
		xr_delete(CurrentOverride);
	}
};

void CInifile::SortAndFilterSection(Sect& Data)
{
	if (Data.Data.size() < 2) return;
	
	static shared_str DLTX_DELETE = "DLTX_DELETE";

	// 1. Sort by Key, then by Depth (Ascending), then by insertionOrder (Descending).
	std::sort(Data.Data.begin(), Data.Data.end(), [](const Item& a, const Item& b)
	{
		// Compare keys alpphabetically
		int res = xr_strcmp(a.first, b.first);
		if (res != 0) return res < 0;

		// Compare depths, lower depth wins
		if (a.depth != b.depth) return a.depth < b.depth;

		// Compare insertionIndex, higher wins
		return a.insertionIndex > b.insertionIndex;
	});

	// 2. Linear pass to keep the first (lowest depth) of each key group, but the item inserted last at that depth wins
	auto write_it = Data.Data.begin();
	for (auto read_it = Data.Data.begin(); read_it != Data.Data.end(); )
	{
		if (write_it != read_it)
		{
			*write_it = std::move(*read_it);
		}

		// Save the key pointer to skip duplicates
		shared_str current_key = write_it->first;
		++write_it;

		// Skip all other kv pairs
		++read_it;
		while (read_it != Data.Data.end() && read_it->first == current_key)
		{
			++read_it;
		}
	}
	Data.Data.erase(write_it, Data.Data.end());
}

// Single-pass LTXLoad that distinguishes override vs base data during parsing
void CInifile::LTXLoad (
		IReader* F,
		LPCSTR path,
		BOOL bIsRootFile,
		string_path currentFileName,
		const shared_str& origin,
		int depth
#ifndef _EDITOR
		, allow_include_func_t allow_include_func
#endif
	)
{
	static shared_str DLTX_DELETE = "DLTX_DELETE";
	Sect* CurrentBase = 0;
	Sect* CurrentOverride = 0;
	const shared_str file_source = ltx_source(currentFileName, origin);
	const LPCSTR source = *file_source ? *file_source : "";
	shared_str itemFilename; // one per file: building it per line took a stream split and three string copies
	xr_string line;
	xr_string str2;
	xr_string continuation;

	BOOL bIsCurrentSectionOverride = FALSE;
	BOOL bHasLoadedModFiles = FALSE;

	static auto InsertParentStringsInMap = [](shared_str SectionName, xr_unordered_flat_map<shared_str, RStringVec>& ParentMap)
	{
		auto It = ParentMap.find(SectionName);

		if (It == ParentMap.end())
		{
			auto result = ParentMap.emplace(SectionName, RStringVec());
			return &result.first->second;
		}

		return &It->second;
	};

	static auto GetParentsSetFromString = [](const char* ParentString, xr_string& str2)
	{
		auto ParentSet = RStringVec();

		u32 ItemCount = _GetItemCount(ParentString);

		for (u32 i = 0; i < ItemCount; i++)
		{
			ParentSet.emplace_back(_GetItem(ParentString, i, str2));
		}

		return ParentSet;
	};

	xr_unordered_flat_set<shared_str> sectionsMarkedForCreate;

	while (!F->eof() || (bIsRootFile && !bHasLoadedModFiles))
	{
		if (!F->eof())
		{
			F->r_string(line);
			trim_ltx_text(line.data());
		}
		else if (!bHasLoadedModFiles && bIsRootFile)
		{
			StashCurrentSection(
				CurrentBase,
				CurrentOverride,
				source
			);
			bHasLoadedModFiles = TRUE;

			if (!m_file_name[0])
			{
				continue;
			}

			// Assemble paths and filename
			MezzStringBuffer split_drive;
			MezzStringBuffer split_dir;
			MezzStringBuffer split_name;

			_splitpath_s(m_file_name, split_drive, split_drive.GetSize(), split_dir, split_dir.GetSize(), split_name, split_name.GetSize(), NULL, 0);

			xr_string FilePath = xr_string(split_drive) + xr_string(split_dir);
			xr_string FileName = split_name;

			// Collect all files that could potentially be confused as a root file by our mod files
			FS_FileSet AmbiguousFiles;
			FS.file_list(AmbiguousFiles, FilePath.c_str(), FS_ListFiles, (FileName + "_*.ltx").c_str());

			// Build the disambiguation prefixes once. The old path copied the complete
			// FS_FileSet for every mod file and compiled/cached dynamic regular expressions.
			xr_vector<xr_string> AmbiguousModPrefixes;
			AmbiguousModPrefixes.reserve(AmbiguousFiles.size());
			for (const auto& ambiguousFile : AmbiguousFiles)
			{
				xr_string name = ambiguousFile.name.c_str();
				if (name.size() <= 4 || name.compare(name.size() - 4, 4, ".ltx") != 0)
					continue;

				name.resize(name.size() - 4);
				AmbiguousModPrefixes.emplace_back(xr_string("mod_") + name + "_");
			}

			// Collect all matching mod files
			FS_FileSet ModFiles;
			FS.file_list(ModFiles, FilePath.c_str(), FS_ListFiles, ("mod_" + FileName + "_*.ltx").c_str());

			// Found mod files, set depth lower than base
			int d = -200;
			int dt = -200;
			for (auto It = ModFiles.begin(); It != ModFiles.end(); ++It)
			{
				xr_string ModFileName = It->name.c_str();

				// A foreign root has the exact shape mod_<other_root>_<non-empty>.ltx.
				// Prefix/suffix checks preserve that rule without regex state or heap churn.
				bool bIsModfileMeantForMe = true;
				for (const xr_string& prefix : AmbiguousModPrefixes)
				{
					if (ModFileName.size() <= prefix.size() + 4)
						continue;
					if (ModFileName.compare(0, prefix.size(), prefix) != 0)
						continue;
					if (ModFileName.compare(ModFileName.size() - 4, 4, ".ltx") == 0)
					{
						bIsModfileMeantForMe = false;
						break;
					}
				}

				if (!bIsModfileMeantForMe)
				{
					continue;
				}

				xr_string ModFileNameStr = ModFileName.c_str();
				loadFile(
					(FilePath + ModFileNameStr).c_str(),
					FilePath.c_str(),
					ModFileName.c_str(),
					currentFileName,
					d
#ifndef _EDITOR
					, allow_include_func
#endif
				);
				d += dt;
			}

			continue;
		}
		char* str = line.data();
		xr_string currentLine = str;

		// Parse comment - single pass instead of multiple strchr calls
		LPSTR comm = strchr(str, ';');
		LPSTR comm_1 = strchr(str, '/');

		if (comm_1 && (*(comm_1 + 1) == '/') && ((!comm) || (comm && (comm_1 < comm))))
		{
			comm = comm_1;
		}

#ifdef DEBUG
		LPSTR comment = 0;
#endif
		if (comm)
		{
			// Check if comment is within quotes
			char quot = '"';
			bool in_quot = false;

			LPCSTR q1 = strchr(str, quot);
			if (q1 && q1 < comm)
			{
				LPCSTR q2 = strchr(++q1, quot);
				if (q2 && q2 > comm)
					in_quot = true;
			}

			if (!in_quot)
			{
				*comm = 0;
#ifdef DEBUG
				comment = comm + 1;
#endif
			}
		}

		trim_ltx_text(str);

		static auto isOverrideSection = [](char* str)
		{
			return strstr(str, "![") == &str[0];
		};

		static auto isSafeOverrideSection = [](char* str)
		{
			return strstr(str, "@[") == &str[0];
		};

		static auto isModSection = [](char* str)
		{
			return isOverrideSection(str) || isSafeOverrideSection(str);
		};

		if (str[0] && (str[0] == '#') && strstr(str, "#include"))
		{
			xr_string include_name;
			R_ASSERT(path && path[0]);
			if (_GetItem(str, 1, include_name, '"'))
			{
				string_path fn, inc_path, folder;
				if (strlen(path) + include_name.size() >= sizeof(fn))
					Debug.fatal(DEBUG_INFO, "LTX include path is too long in %s", source);
				LPCSTR inc_name = include_name.c_str();
				strconcat(sizeof(fn), fn, path, inc_name);
				_splitpath(fn, inc_path, folder, 0, 0);
				xr_strcat(inc_path, sizeof(inc_path), folder);

				if (strstr(inc_name, "*.ltx"))
				{
					FS_FileSet fset;
					FS.file_list(fset, inc_path, FS_ListFiles, inc_name);

					for (FS_FileSet::iterator it = fset.begin(); it != fset.end(); it++)
					{
						LPCSTR _name = it->name.c_str();
						string_path _fn;
						strconcat(sizeof(_fn), _fn, inc_path, _name);

						// Include file, increase depth by 1 from either mod file or base file
						loadFile(
							_fn,
							inc_path,
							_name,
							currentFileName,
							depth + 1
#ifndef _EDITOR
							, allow_include_func
#endif
						);
					}
				}
				// Include file, increase depth by 1 from either mod file or base file
				else
					loadFile(
						fn,
						inc_path,
						inc_name,
						currentFileName,
						depth + 1
#ifndef _EDITOR
						, allow_include_func
#endif
					);
			}

			continue;
		}
		else if (str[0] && strstr(str, "!![") == &str[0])
		{
			// Section delete
			StashCurrentSection(
				CurrentBase,
				CurrentOverride,
				source
			);

			u32 SectionNameStartPos = 3;
			char* section_end = strchr(str + SectionNameStartPos, ']');
			if (!section_end)
				Debug.fatal(DEBUG_INFO, "Missing closing bracket in LTX section in %s", source);
			xr_string SecName(str + SectionNameStartPos, section_end);
			for (auto i = SecName.begin(); i != SecName.end(); ++i)
			{
				*i = tolower(*i);
			}
			Msg("[DLTX] [%s] Encountered %s, mark section to delete", m_file_name, str);
			SectionsToDelete.insert(SecName.c_str());

			continue;
		}
		else if ((str[0] && (str[0] == '[')) || isModSection(str))
		{
			// New section - stash previous
			StashCurrentSection(
				CurrentBase,
				CurrentOverride,
				source
			);

			u32 SectionNameStartPos = (isModSection(str) ? 2 : 1);
			char* section_end = strchr(str + SectionNameStartPos, ']');
			if (!section_end)
				Debug.fatal(DEBUG_INFO, "Missing closing bracket in LTX section in %s", source);
			xr_string SecName(str + SectionNameStartPos, section_end);
			for (auto i = SecName.begin(); i != SecName.end(); ++i)
			{
				*i = tolower(*i);
			}

			bIsCurrentSectionOverride = false;
			if (isOverrideSection(str))
			{
				bIsCurrentSectionOverride = true;
			}
			else if (isSafeOverrideSection(str))
			{
				bIsCurrentSectionOverride = true;
				auto SectIt = BaseData.find(SecName.c_str());
				if (SectIt == BaseData.end())
				{
					sectionsMarkedForCreate.insert(SecName.c_str());
				}
			}

			// Create appropriate section (base or override)
			if (bIsCurrentSectionOverride)
			{
				CurrentOverride = xr_new<Sect>();
				CurrentOverride->Name = SecName.c_str();
			}
			else
			{
				CurrentBase = xr_new<Sect>();
				CurrentBase->Name = SecName.c_str();
			}

			// Handle section inheritance
			LPCSTR inherited_names = strstr(str, "]:");
			if (0 != inherited_names)
			{
				VERIFY2(m_flags.test(eReadOnly), "Allow for readonly mode only.");
				inherited_names += 2;

				auto CurrentParents = GetParentsSetFromString(
					inherited_names,
					str2
				);

				if (bIsCurrentSectionOverride)
				{
					auto* SectionParents = InsertParentStringsInMap(SecName.c_str(), OverrideParentDataMap);
					MergeParentSet(SectionParents, &CurrentParents, true);
				}
				else
				{
					auto* SectionParents = InsertParentStringsInMap(SecName.c_str(), BaseParentDataMap);
					MergeParentSet(SectionParents, &CurrentParents, true);
				}
			}

			continue;
		}
		else if (str[0] && str[0] != ';')
		{
			// name = value
			bool bIsDelete = str[0] == '!';

			str2.clear();
			char* name = str + (bIsDelete ? 1 : 0);
			if (char* value = strchr(name, '='))
			{
				*value++ = 0;
				trim_ltx_text(name);
				BOOL inside_quotes = append_ltx_text(str2, value);
				while (inside_quotes)
				{
					if (F->eof())
						Debug.fatal(DEBUG_INFO, "Unterminated quoted LTX value '%s' in %s", name, source);
					F->r_string(continuation);
					str2 += "\r\n";
					inside_quotes = append_ltx_text(str2, continuation.c_str(), inside_quotes);
					if (inside_quotes && is_empty_line_now(F))
						str2 += "\r\n";
				}
			}
			else
				trim_ltx_text(name);

			Item I;
			I.first = (name[0] ? name : NULL);
			if (!I.first)
			{
                if (print_dltx_warnings)
				    Msg("~[DLTX] WARNING: Malformed line %s in file %s, can't get key name, skipping, section data might be altered unexpectedly", currentLine.c_str(), currentFileName);
				continue;
			}
			I.second = bIsDelete ? DLTX_DELETE.c_str() : (str2.empty() ? NULL : str2.c_str());

			if (!itemFilename)
				itemFilename = toLowerCaseCopy(trimCopy(getFilename(std::string(currentFileName)))).c_str();
			I.filename = itemFilename;
			I.depth = depth;

			if (*I.first || *I.second)
			{
				// Insert into appropriate current section
				if (CurrentBase)
					insert_item(CurrentBase, I);
				if (CurrentOverride)
					insert_item(CurrentOverride, I);
			}

			continue;
		}
	}

	StashCurrentSection(
		CurrentBase,
		CurrentOverride,
		source
	);

	// Create empty sections that were marked with @[ and weren't defined normally
	for (auto& SecName : sectionsMarkedForCreate)
	{
		auto SectIt = BaseData.find(SecName);
		if (SectIt == BaseData.end())
		{
			CurrentBase = xr_new<Sect>();
			CurrentBase->Name = SecName.c_str();
			BaseData.emplace(CurrentBase->Name, *CurrentBase);
			OverrideToFilename[CurrentBase->Name].insert(source);
			SectionToFilename[CurrentBase->Name] = source;
			xr_delete(CurrentBase);
		}
	}
};

CInifile::Items CInifile::MergeSections(
		const CInifile::Items& BaseItems,
		const CInifile::Items& OverrideItems,
		xr_unordered_flat_set<shared_str>& DeletedItems,
		bool IsMergingBaseAndMod
	)
{
	static shared_str DLTX_DELETE = "DLTX_DELETE";

	Items Result;
	Result.reserve(BaseItems.size() + OverrideItems.size());
	auto b_it = BaseItems.begin();
	auto o_it = OverrideItems.begin();

	while (b_it != BaseItems.end() || o_it != OverrideItems.end())
	{
		// 1. Handle end of streams
		if (b_it == BaseItems.end()) 
		{
			if (o_it->second == DLTX_DELETE)
			{
				if (IsMergingBaseAndMod)
				{
					DeletedItems.insert(o_it->first);
				}
			}
			else
			{
				Result.push_back(*o_it);	
			}

			o_it++;
			continue;
		}

		if (o_it == OverrideItems.end()) 
		{ 
			Result.push_back(*b_it++);
			continue; 
		}

		// 2. Compare Keys
		int cmp = xr_strcmp(b_it->first, o_it->first);

		if (cmp < 0)
		{
			// Base has a key that Override doesn't touch. Keep it.
			Result.push_back(*b_it++);
		}
		else if (cmp > 0)
		{
			// Override has a new key. Add it.
			// Check for DLTX_DELETE token and in Base+Mod merge, Add to DeletedItems for later CSV processing
			if (o_it->second == DLTX_DELETE)
			{
				if (IsMergingBaseAndMod)
				{
					DeletedItems.insert(o_it->first);
				}
			}
			else
			{
				Result.push_back(*o_it);
			}
			o_it++;
		}
		else
		{
			// Collision, key exists in both.
			// Override wins
			// Check for DLTX_DELETE token and
			// 1. In Base+Mod merge, Add to DeletedItems for later CSV processing
			// 2. In Parent+Base check, push Parent KV pair
			if (o_it->second == DLTX_DELETE)
			{
				if (IsMergingBaseAndMod)
				{
					DeletedItems.insert(o_it->first);
				}
				else
				{
					Result.push_back(*b_it);
				}
			}
			else
			{
				Result.push_back(*o_it);
			}
				
			o_it++;
			b_it++;
		}
	}
	return Result;
}

const CInifile::Items& CInifile::EvaluateSection(
	shared_str SectionName,
	EvaluationsContext& Evaluations,
	string_path currentFileName
)
{
	auto cache_it = Evaluations.ResolvedCache.find(SectionName);
	if (cache_it != Evaluations.ResolvedCache.end())
	{
		return cache_it->second;
	}

	if (Evaluations.IsInStack(SectionName))
	{
		Debug.fatal(DEBUG_INFO, "[DLTX] Section '%s' has cyclical dependencies. Cycle loop %s. Check this file and its DLTX mods: %s, mod file %s",
			SectionName.c_str(),
			Evaluations.GetRecursionStackAsString().c_str(),
			m_file_name,
			currentFileName
		);
	}

	Evaluations.RecursionStack.push_back(SectionName);

	static shared_str DLTX_DELETE = "DLTX_DELETE";

	auto BaseParentsIt = BaseParentDataMap.find(SectionName);
	auto OverrideParentsIt = OverrideParentDataMap.find(SectionName);

	auto* BaseParents = (BaseParentsIt != BaseParentDataMap.end()) ? &BaseParentsIt->second : nullptr;
	auto* OverrideParents = (OverrideParentsIt != OverrideParentDataMap.end()) ? &OverrideParentsIt->second : nullptr;

	// Create base parents map if override parents exist
	if (OverrideParents && !BaseParents)
	{
		auto result = BaseParentDataMap.emplace(SectionName, RStringVec());
		BaseParentsIt = BaseParentDataMap.find(SectionName);
		BaseParents = (BaseParentsIt != BaseParentDataMap.end()) ? &BaseParentsIt->second : nullptr;
		MergeParentSet(BaseParents, OverrideParents, false);
	}
	else if (BaseParents && OverrideParents)
	{
		MergeParentSet(BaseParents, OverrideParents, false);
	}

	Items ResolvedParents;
	xr_unordered_flat_set<shared_str> DeletedItems;
	if (BaseParents)
	{
		for (const auto& parent : *BaseParents)
		{
			auto BaseDataIt = BaseData.find(parent);
			if (BaseDataIt == BaseData.end())
			{
				auto OverrideDataIt = OverrideData.find(parent);
				if (OverrideDataIt != OverrideData.end())
				{
                    if (print_dltx_warnings)
                    {
                        Msg("~[DLTX] WARNING: Section '%s' has parent '%s' that is defined as Override. Creating parent for backwards compatibility. Check this file and its DLTX mods: %s, mod file %s",
                            SectionName.c_str(),
                            parent.c_str(),
                            m_file_name,
                            currentFileName
                        );
                    }
					BaseData[parent].Name = parent;
				}
				else
				{
                    if (print_dltx_warnings)
                    {
                        Msg("~[DLTX] WARNING: Section '%s' inherits from non-existent section '%s'. Creating fallback empty parent section. Check this file and its DLTX mods: %s, mod file %s",
                            SectionName.c_str(),
                            parent.c_str(),
                            m_file_name,
                            currentFileName
                        );
                    }
					BaseData[parent].Name = parent;
				}
			}
			const Items& ParentData = EvaluateSection(parent, Evaluations, currentFileName);
			ResolvedParents = MergeSections(ResolvedParents, ParentData, DeletedItems, false);
		}
	}

	// Most sections do not have a DLTX override. Keep their base Items in-place
	// instead of copying the whole vector only to copy it again into CurrentResult.
	// A temporary merged vector is materialized only for sections that actually
	// have override data.
	const Items& BaseItems = BaseData[SectionName].Data;
	const Items* BaseAndMods = &BaseItems;
	Items ResolvedBaseAndMods;
	auto o_it = OverrideData.find(SectionName);
	if (o_it != OverrideData.end())
	{
		ResolvedBaseAndMods = MergeSections(BaseItems, o_it->second.Data, DeletedItems, true);
		BaseAndMods = &ResolvedBaseAndMods;
		OverrideData.erase(o_it);
	}
	Items CurrentResult = MergeSections(ResolvedParents, *BaseAndMods, DeletedItems, false);

	// Optimized list splitting and joining with reduced allocations
	static auto split_list = [](shared_str items, char delimiter = ',')
	{
		xr_vector<std::string_view> vec;
		vec.reserve(16);  // Pre-allocate for typical list sizes

		const char* str = items.c_str();
		if (!str || *str == '\0') return vec;

		const char* start = str;
		const char* current = str;

		while (true)
		{
			if (*current == delimiter || *current == '\0')
			{
				// Calculate range
				const char* t_start = start;
				const char* t_end = current;

				// Trim leading whitespace
				while (t_start < t_end && isspace((unsigned char)*t_start)) t_start++;
				// Trim trailing whitespace
				while (t_end > t_start && isspace((unsigned char)*(t_end - 1))) t_end--;

				// Only add if not empty (handles ", ,")
				if (t_start < t_end)
				{
					vec.emplace_back(t_start, t_end - t_start);
				}

				if (*current == '\0') break;
				start = current + 1;
			}
			current++;
		}

		return vec;
	};

	// Store result back - optimized join with pre-calculated capacity
	static auto join_list = [](const xr_vector<std::string_view>& items_vec, char delimiter = ',')
	{
		if (items_vec.empty())
			return xr_string();

		// 1. Calculate exact size (avoiding the +delimiter on the last element)
		size_t total_size = 0;
		for (const auto& i : items_vec)
			total_size += i.length();

		total_size += (items_vec.size() - 1); // space for delimiters

		// 2. Build the string
		xr_string ret;
		ret.reserve(total_size);

		for (size_t idx = 0; idx < items_vec.size(); ++idx)
		{
			if (idx > 0)
				ret.push_back(delimiter);

			ret.append(items_vec[idx]);
		}
		return ret;
	};

	// Process list modifications
	if (OverrideModifyListData.find(SectionName) != OverrideModifyListData.end())
	{
		// 1. Pre-sort the modifications by key (ignoring the > / < prefix for the sort) and insertionIndex
		// This allows us to walk through CurrentSect.Data and OverrideModifyListData simultaneously.
		auto& overrideData = OverrideModifyListData[SectionName];
		if (!overrideData.empty())
		{
			std::sort(overrideData.begin(), overrideData.end(), [](const Item& a, const Item& b)
			{
				int res = xr_strcmp((*a.first) + 1, (*b.first) + 1);
				if (res != 0) return res < 0;

				// Preserve original file and line order
				return a.insertionIndex < b.insertionIndex;
			});

			Items result;
			result.reserve(CurrentResult.size() + overrideData.size());

			auto data_it = CurrentResult.begin();
			auto mod_it = overrideData.begin();

			while (data_it != CurrentResult.end() || mod_it != overrideData.end())
			{
				// If we have a modification, check if it's valid (has a value)
				if (mod_it != overrideData.end()) {
					if (mod_it->second == NULL) {
						mod_it++; // Skip modification with empty value
						continue;
					}
				}

				// Find the current "Active Key" to process
				shared_str active_key;
				if (mod_it != overrideData.end() && data_it != CurrentResult.end())
				{
					shared_str mod_key = ((*mod_it->first) + 1);
					int cmp = xr_strcmp(data_it->first, mod_key);
					active_key = (cmp <= 0) ? data_it->first : mod_key;
				}
				else if (mod_it != overrideData.end())
					active_key = ((*mod_it->first) + 1);
				else
					active_key = data_it->first;

				// 2. Identify if we have an existing item and any mods for this key
				Item* existing = (data_it != CurrentResult.end() && data_it->first == active_key) ? &(*data_it) : nullptr;

				// 3. Process all mods for this specific key in a sub-loop
				if (mod_it != overrideData.end() && xr_strcmp((*mod_it->first) + 1, active_key) == 0)
				{
					// Check if this is a new entry or a modification
					Item working_item;
					bool exists_in_output = false;

					if (existing)
					{
						working_item = std::move(*existing);
						exists_in_output = true;
						data_it++;
					}
					else
					{
						// Check deletedItems block for brand new keys
						if (DeletedItems.find(active_key) == DeletedItems.end())
						{
							working_item.first = active_key;
							working_item.second = ""; // Start empty
							exists_in_output = true;
						}
					}

					// Apply all mods for this key (e.g., <item, then >newitem1, then >newitem3)
					while (mod_it != overrideData.end() && xr_strcmp((*mod_it->first) + 1, active_key) == 0)
					{
						if (exists_in_output && mod_it->second != NULL)
						{
							ModifyListType op = static_cast<ModifyListType>((*mod_it->first)[0]);

							auto sect_it_items_vec = split_list(working_item.second);
							auto I_items_vec = split_list(mod_it->second);

							if (op == ModifyListType::Insert)
							{
								for (const auto& item : I_items_vec)
								{
									sect_it_items_vec.push_back(item);
								}
							}
							else if (op == ModifyListType::Remove)
							{
								sect_it_items_vec.erase(std::remove_if(sect_it_items_vec.begin(), sect_it_items_vec.end(), [&I_items_vec](std::string_view existing_item)
								{
									// Check if the existing item is in our "to remove" list
									return std::find(I_items_vec.begin(), I_items_vec.end(), existing_item) != I_items_vec.end();
								}), sect_it_items_vec.end());
							}

							working_item.second = join_list(sect_it_items_vec).c_str();
							working_item.filename = mod_it->filename;
						}
						mod_it++;
					}

					if (exists_in_output && working_item.second.size())
					{
						result.push_back(std::move(working_item));
					}
				}
				else
				{
					// No mods for this key, just move the data item if it exists
					if (existing)
					{
						result.push_back(std::move(*data_it));
						data_it++;
					}
				}
			}

			CurrentResult.swap(result);
		}
	}

	Evaluations.RecursionStack.pop_back();
	if (CurrentResult.capacity() > CurrentResult.size() * 2u + 32u)
		CurrentResult.shrink_to_fit();
	auto inserted = Evaluations.ResolvedCache.emplace(SectionName, std::move(CurrentResult));
	R_ASSERT(inserted.second);
	return inserted.first->second;
};

void CInifile::Load(IReader* F, LPCSTR path, const shared_str& origin
#ifndef _EDITOR
                    , allow_include_func_t allow_include_func
#endif
)
{
	R_ASSERT(F);
	
	static shared_str DLTX_DELETE = "DLTX_DELETE";
	string_path currentFileName;

	// Assemble paths and filename
	MezzStringBuffer split_drive;
	MezzStringBuffer split_dir;
	MezzStringBuffer split_name;
	MezzStringBuffer split_ext;

	_splitpath_s(m_file_name, split_drive, split_drive.GetSize(), split_dir, split_dir.GetSize(), split_name, split_name.GetSize(), split_ext, split_ext.GetSize());

	xr_string FileName = xr_string(split_name) + xr_string(split_ext);
	strcpy(currentFileName, FileName.c_str());

	// CRITICAL OPTIMIZATION: Single-pass load instead of double read
	// Parse both base and override data in one pass
	// Start with depth 0
	LTXLoad(
		F,
		path,
		true,
		currentFileName,
		origin,
		0
#ifndef _EDITOR
		, allow_include_func
#endif
	);

	// Sort items by depth and name
	for (auto& [k, v] : BaseData)
		SortAndFilterSection(v);
	for (auto& [k, v] : OverrideData)
		SortAndFilterSection(v);

	// Merge base and override data together
	EvaluationsContext Evaluations;
	Evaluations.ResolvedCache.reserve(BaseData.size() + OverrideData.size());
	{
		RStringVec BaseDataSectionNames;
		BaseDataSectionNames.reserve(BaseData.size());
		for (const auto& SectPair : BaseData)
			BaseDataSectionNames.push_back(SectPair.first);
		for (const auto& SectName : BaseDataSectionNames)
			EvaluateSection(SectName, Evaluations, currentFileName);
	}

	// Evaluation is complete. These tables are construction-only and can be
	// returned before DATA and its optional persistent cache coexist in memory.
	BaseParentDataMap.clear();
	BaseParentDataMap.rehash(0);
	BaseData.clear();
	BaseData.rehash(0);
	OverrideParentDataMap.clear();
	OverrideParentDataMap.rehash(0);
	OverrideModifyListData.clear();
	OverrideModifyListData.rehash(0);
	Evaluations.RecursionStack.clear_and_free();

	auto& ResolvedData = Evaluations.ResolvedCache;
	// Handle marked-for-delete sections
	for (auto &s : SectionsToDelete)
	{
		Msg("[DLTX] [%s] Found section %s to delete", m_file_name, s.c_str());
		auto it = ResolvedData.find(s);
		if (it != ResolvedData.end())
		{
			Msg("[DLTX] [%s] Deleting section %s", m_file_name, s.c_str());
			ResolvedData.erase(it);
			auto s_it = OverrideData.find(s);
			if (s_it != OverrideData.end())
			{
				Msg("[DLTX] [%s] Deleting overrides for section %s", m_file_name, s.c_str());
				OverrideData.erase(s_it);
			}
		}
	}

	// Report unresolved overrides before dropping the remaining DLTX build maps.
	if (OverrideData.size())
	{
		if (print_dltx_warnings)
		{
			for (const auto& [k, v] : OverrideData)
			{
				auto override_filenames = OverrideToFilename.find(k);
				if (override_filenames != OverrideToFilename.end())
				{
					for (const auto& override_filename : override_filenames->second)
					{
						Msg("~[DLTX] WARNING: Attemped to override section '%s', which doesn't exist. Ensure that a base section with the same name is loaded first. Check this file and its DLTX mods: %s, mod file %s", k.c_str(), m_file_name, override_filename.c_str());
					}
				}
			}
		}
	}


	OverrideToFilename.clear();
	OverrideToFilename.rehash(0);
	SectionsToDelete.clear();
	SectionsToDelete.rehash(0);
	OverrideData.clear();
	OverrideData.rehash(0);

	// Move finalized section vectors into the public sorted representation.
	// ResolvedData is only a construction cache at this point, so release its
	// hash table before making an optional persistent cache copy. This lowers
	// peak RAM during large DLTX merges.
	InsertIntoDATA(ResolvedData);
	SectionToFilename.clear();
	SectionToFilename.rehash(0);
	ResolvedData.clear();
	ResolvedData.rehash(0);

	if (dltx_use_cache && IsValidFileNameForCache())
	{
		const size_t approx_bytes = estimate_ini_root_bytes(DATA);
		if (approx_bytes <= dltx_cache_max_entry_bytes())
		{
			Root cached_copy = DATA;
			xr_string FileName(m_file_name);
			toLowerCase(FileName);
			xrCriticalSectionGuard g(CacheCS);

			auto existing = CachedData.find(FileName);
			if (existing == CachedData.end())
			{
				while (!CachedData.empty() && CachedDataBytes + approx_bytes > dltx_cache_budget_bytes())
				{
					auto oldest = CachedData.begin();
					for (auto it = CachedData.begin(); it != CachedData.end(); ++it)
						if (it->second.last_use < oldest->second.last_use)
							oldest = it;
					CachedDataBytes -= _min(CachedDataBytes, oldest->second.approx_bytes);
					CachedData.erase(oldest);
				}

				CachedIniData entry;
				entry.data = std::move(cached_copy);
				entry.approx_bytes = approx_bytes;
				entry.last_use = ++CachedDataClock;
				CachedData.emplace(std::move(FileName), std::move(entry));
				CachedDataBytes += approx_bytes;
			}
			else
			{
				existing->second.last_use = ++CachedDataClock;
			}
		}
	}

	RebuildLookupCaches();
}

// demonized: print DLTX override info
void CInifile::DLTX_print(LPCSTR sec, LPCSTR line)
{
	Msg("%s", m_file_name);
	if (!sec) {
		for (const auto& d : DATA) {
			Msg("[%s]", d.Name.c_str());
			for (const auto& s : d.Data) {
				printIniItemLine(s);
			}
		}
		return;
	}

	if (!section_exist(sec)) {
		Msg("![DLTX_print] no section exists by name %s", sec);
		return;
	}

	Sect& I = r_section(sec);

	if (!line) {
		Msg("[%s]", I.Name.c_str());
		for (const auto& s : I.Data) {
			printIniItemLine(s);
		}
		return;
	}

	if (!line_exist(sec, line)) {
		Msg("![DLTX_print] no line %s exists in section %s", line, sec);
		return;
	}

	auto A = std::lower_bound(I.Data.begin(), I.Data.end(), line, item_comparator());
	if (A != I.Data.end() && xr_strcmp(*A->first, line) == 0)
	{
		Msg("[%s]", I.Name.c_str());
		printIniItemLine(*A);
	}
	
}
LPCSTR CInifile::DLTX_getFilenameOfLine(LPCSTR sec, LPCSTR line)
{
	if (!sec) {
		Msg("![DLTX_getFilenameOfLine] no section provided");
		return nullptr;
	}

	if (!line) {
		Msg("![DLTX_getFilenameOfLine] no line provided for section %s", sec);
		return nullptr;
	}

	if (!section_exist(sec)) {
		Msg("![DLTX_getFilenameOfLine] no section exists by name %s", sec);
		return nullptr;
	}

	if (!line_exist(sec, line)) {
		Msg("![DLTX_getFilenameOfLine] no line %s exists in section %s", line, sec);
		return nullptr;
	}

	Sect& I = r_section(sec);
	auto A = std::lower_bound(I.Data.begin(), I.Data.end(), line, item_comparator());
	if (A != I.Data.end() && xr_strcmp(*A->first, line) == 0)
	{
		auto fname = A->filename.c_str();
		return fname;
	}
	return nullptr;
}
bool CInifile::DLTX_isOverride(LPCSTR sec, LPCSTR line)
{
	auto fname = DLTX_getFilenameOfLine(sec, line);
	if (!fname) {
		return false;
	}
	return xr_string(fname).find("mod_") == 0;
}

void CInifile::save_as(IWriter& writer, bool bcheck) const
{
	xr_string line;
	xr_string decorated;
	for (const Sect& section : DATA)
	{
		line.assign("[").append(section.Name.c_str()).append("]");
		writer.w_string(line.c_str());
		if (bcheck)
		{
			string128 details;
			xr_sprintf(details, sizeof(details), "; %d %d %d", section.Name._get()->dwCRC,
			           section.Name._get()->dwReference.load(std::memory_order_relaxed),
			           section.Name._get()->dwLength);
			writer.w_string(details);
		}

		for (const Item& item : section.Data)
		{
			if (!*item.first)
				continue;

			line.assign(8, ' ').append(item.first.c_str());
			if (item.first.size() < 32)
				line.append(32 - item.first.size(), ' ');
			line += " = ";
			if (*item.second)
			{
				// Commas outside quotes can each add one space.
				decorated.resize(size_t(item.second.size()) * 2 + 1);
				_decorate(decorated.data(), *item.second);
				line += decorated.c_str();
			}
			_TrimRight(line.data());
			writer.w_string(line.c_str());
		}
		writer.w_string(" ");
	}
}

bool CInifile::save_as(LPCSTR new_fname)
{
	// save if needed
	if (new_fname && new_fname[0])
		xr_strcpy(m_file_name, sizeof(m_file_name), new_fname);

	R_ASSERT(m_file_name&&m_file_name[0]);
	IWriter* F = FS.w_open_ex(m_file_name);
	if (!F)
		return (false);

	xr_string FileName(m_file_name);
	toLowerCase(FileName);
	InvalidateCache(FileName.c_str());
	save_as(*F);
	FS.w_close(F);
	return (true);
}

BOOL CInifile::section_exist(LPCSTR S) const
{
	if (!S || !S[0])
		return FALSE;
	const auto cached = m_SectionLookup.find(name_view(S));
	if (cached != m_SectionLookup.end() && cached->second < DATA.size())
	{
		const Sect& section = DATA[cached->second];
		if (*section.Name && xr_strcmp(*section.Name, S) == 0)
			return TRUE;
	}

	// Writable INIs can be modified between lookups. Preserve the original sorted
	// fallback so callers remain correct even before the post-write index rebuild.
	RootCIt I = std::lower_bound(DATA.begin(), DATA.end(), S, sect_pred);
	return (I != DATA.end() && xr_strcmp(*(*I).Name, S) == 0);
}

BOOL CInifile::line_exist(LPCSTR S, LPCSTR L) const
{
	return find_item(S, L) != nullptr;
}

const CInifile::Item* CInifile::find_item(LPCSTR S, LPCSTR L) const
{
	if (!S || !L || !S[0] || !L[0])
		return nullptr;

	const auto section_it = m_SectionLookup.find(name_view(S));
	if (section_it != m_SectionLookup.end())
	{
		const u32 section_index = section_it->second;
		if (section_index < DATA.size() && section_index < m_LineLookup.size())
		{
			const Sect& section = DATA[section_index];
			if (*section.Name && xr_strcmp(*section.Name, S) == 0)
			{
				const auto line_it = m_LineLookup[section_index].find(name_view(L));
				if (line_it != m_LineLookup[section_index].end() && line_it->second < section.Data.size())
				{
					const Item& item = section.Data[line_it->second];
					if (*item.first && xr_strcmp(*item.first, L) == 0)
						return &item;
				}

				// Small sections have no line index, and misses are common: search the
				// section found above instead of looking it up twice more.
				auto A = std::lower_bound(section.Data.begin(), section.Data.end(), L, item_comparator());
				return A != section.Data.end() && xr_strcmp(*A->first, L) == 0 ? &*A : nullptr;
			}
		}
	}

	const auto section = std::lower_bound(DATA.begin(), DATA.end(), S, sect_pred);
	if (section == DATA.end() || xr_strcmp(*section->Name, S) != 0)
		return nullptr;
	const auto item = std::lower_bound(section->Data.begin(), section->Data.end(), L, item_comparator());
	return item != section->Data.end() && xr_strcmp(*item->first, L) == 0 ? &*item : nullptr;
}

u32 CInifile::line_count(LPCSTR Sname) const
{
	Sect& S = r_section(Sname);
	auto I = S.Data.begin();
	u32 C = 0;
	for (; I != S.Data.end(); I++) if (*I->first) C++;
	return C;
}

u32 CInifile::section_count() const
{
	return DATA.size();
}


//--------------------------------------------------------------------------------------
CInifile::Sect& CInifile::r_section(const shared_str& S) const { return r_section(*S); }
BOOL CInifile::line_exist(const shared_str& S, const shared_str& L) const { return line_exist(*S, *L); }
u32 CInifile::line_count(const shared_str& S) const { return line_count(*S); }
BOOL CInifile::section_exist(const shared_str& S) const { return section_exist(*S); }

//--------------------------------------------------------------------------------------
// Read functions
//--------------------------------------------------------------------------------------
CInifile::Sect& CInifile::r_section(LPCSTR S) const
{
	R_ASSERT2(S && strlen(S),
	         "Empty section (null\\'') passed into CInifile::r_section(). See info above ^, check your configs and 'call stack'.")
	; //--#SM+#--

	char section[256];
	xr_strcpy(section, sizeof(section), S);
	strlwr(section);

	const auto cached = m_SectionLookup.find(name_view(section));
	if (cached != m_SectionLookup.end() && cached->second < DATA.size())
	{
		const Sect& cached_section = DATA[cached->second];
		if (*cached_section.Name && xr_strcmp(*cached_section.Name, section) == 0)
			return const_cast<CInifile::Sect&>(cached_section);
	}

	RootCIt I = std::lower_bound(DATA.begin(), DATA.end(), section, sect_pred);
	if (!(I != DATA.end() && xr_strcmp(*(*I).Name, section) == 0))
	{
		if (m_file_name[0])
			Debug.fatal(DEBUG_INFO, "Can't open section '%s' while reading %s", S, ltx_basename(m_file_name));
		else
			Debug.fatal(DEBUG_INFO, "Can't open section '%s'", S);
	}
    const CInifile::Sect& res = *I;
	return const_cast<CInifile::Sect&>(res);
}

LPCSTR CInifile::r_string(LPCSTR S, LPCSTR L) const
{
	if (!S || !L || !strlen(S) || !strlen(L)) //--#SM+#-- [fix for one of "xrDebug - Invalid handler" error log]
	{
		Msg("!![ERROR] CInifile::r_string: S = [%s], L = [%s]", S, L);
	}

	Sect const& I = r_section(S);
	// r_section returns an element of DATA; a stale line index is caught by the name check below.
	const size_t section_index = &I - DATA.data();
	if (section_index < m_LineLookup.size())
	{
		const auto& line_lookup = m_LineLookup[section_index];
		const auto line_it = line_lookup.find(name_view(L));
		if (line_it != line_lookup.end() && line_it->second < I.Data.size())
		{
			const Item& item = I.Data[line_it->second];
			if (*item.first && xr_strcmp(*item.first, L) == 0)
				return *item.second;
		}
	}

	auto A = std::lower_bound(I.Data.begin(), I.Data.end(), L, item_comparator());
	if (A != I.Data.end() && xr_strcmp(*A->first, L) == 0)
	{
		shared_str V = A->second;
		LPCSTR res = *V;
		return res;
	}
	if (const LPCSTR source = *I.Source; source && *source)
		Debug.fatal(DEBUG_INFO, "Can't find variable %s in [%s]; section defined in %s", L, S, source);
	else
		Debug.fatal(DEBUG_INFO, "Can't find variable %s in [%s]", L, S);
	return 0;
}

shared_str CInifile::r_string_wb(LPCSTR S, LPCSTR L) const
{
	LPCSTR _base = r_string(S, L);

	if (0 == _base) return shared_str(0);

	xr_string value(_base);
	if (!value.empty() && value.back() == '"')
		value.pop_back();
	return shared_str(value.c_str() + (!value.empty() && value.front() == '"'));
}

u8 CInifile::r_u8(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	return u8(atoi(C));
}

u16 CInifile::r_u16(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	return u16(atoi(C));
}

u32 CInifile::r_u32(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	return u32(atoi(C));
}

u64 CInifile::r_u64(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
#ifndef _EDITOR
	return _strtoui64(C, NULL, 10);
#else
    return (u64)_atoi64(C);
#endif
}

s64 CInifile::r_s64(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	return _atoi64(C);
}

s8 CInifile::r_s8(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	return s8(atoi(C));
}

s16 CInifile::r_s16(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	return s16(atoi(C));
}

s32 CInifile::r_s32(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	return s32(atoi(C));
}

float CInifile::r_float(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	return float(atof(C));
}

Fcolor CInifile::r_fcolor(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	Fcolor V = {0, 0, 0, 0};
	sscanf(C, "%f,%f,%f,%f", &V.r, &V.g, &V.b, &V.a);
	return V;
}

u32 CInifile::r_color(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	u32 r = 0, g = 0, b = 0, a = 255;
	sscanf(C, "%d,%d,%d,%d", &r, &g, &b, &a);
	return color_rgba(r, g, b, a);
}

Ivector2 CInifile::r_ivector2(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	Ivector2 V = {0, 0};
	sscanf(C, "%d,%d", &V.x, &V.y);
	return V;
}

Ivector3 CInifile::r_ivector3(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	Ivector V = {0, 0, 0};
	sscanf(C, "%d,%d,%d", &V.x, &V.y, &V.z);
	return V;
}

Ivector4 CInifile::r_ivector4(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	Ivector4 V = {0, 0, 0, 0};
	sscanf(C, "%d,%d,%d,%d", &V.x, &V.y, &V.z, &V.w);
	return V;
}

Fvector2 CInifile::r_fvector2(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	Fvector2 V = {0.f, 0.f};
	sscanf(C, "%f,%f", &V.x, &V.y);
	return V;
}

Fvector3 CInifile::r_fvector3(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	Fvector3 V = {0.f, 0.f, 0.f};
	sscanf(C, "%f,%f,%f", &V.x, &V.y, &V.z);
	return V;
}

Fvector4 CInifile::r_fvector4(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	Fvector4 V = {0.f, 0.f, 0.f, 0.f};
	sscanf(C, "%f,%f,%f,%f", &V.x, &V.y, &V.z, &V.w);
	return V;
}

BOOL CInifile::r_bool(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	VERIFY2(
		xr_strlen(C) <= 5,
		make_string(
			"\"%s\" is not a valid bool value, section[%s], line[%s]",
			C,
			S,
			L
		)
	);
	char B[8];
	strncpy_s(B, sizeof(B), C, 7);
	B[7] = 0;
	strlwr(B);
	return IsBOOL(B);
}

CLASS_ID CInifile::r_clsid(LPCSTR S, LPCSTR L) const
{
	LPCSTR C = r_string(S, L);
	return TEXT2CLSID(C);
}

int CInifile::r_token(LPCSTR S, LPCSTR L, const xr_token* token_list) const
{
	LPCSTR C = r_string(S, L);
	for (int i = 0; token_list[i].name; i++)
		if (!stricmp(C, token_list[i].name))
			return token_list[i].id;
	return 0;
}

BOOL CInifile::r_line(LPCSTR S, int L, const char** N, const char** V) const
{
	Sect& SS = r_section(S);
	if (L >= (int)SS.Data.size() || L < 0) return FALSE;
	for (SectCIt I = SS.Data.begin(); I != SS.Data.end(); I++)
		if (!(L--))
		{
			*N = *I->first;
			*V = *I->second;
			return TRUE;
		}
	return FALSE;
}

BOOL CInifile::r_line(const shared_str& S, int L, const char** N, const char** V) const
{
	return r_line(*S, L, N, V);
}

//--------------------------------------------------------------------------------------------------------
// Write functions
//--------------------------------------------------------------------------------------
void CInifile::w_string(LPCSTR S, LPCSTR L, LPCSTR V, LPCSTR comment)
{
	R_ASSERT(!m_flags.test(eReadOnly));

	// section
	xr_string section;
	append_ltx_text(section, S);
	char* sect = _strlwr(section.data());

	if (!section_exist(sect))
	{
		// create _new_ section
		RootIt I = std::lower_bound(DATA.begin(), DATA.end(), sect, sect_pred);
		DATA.insert(I, Sect{ sect });
		RebuildLookupCaches();
	}

	// parse line/value
	xr_string line;
	append_ltx_text(line, L);
	xr_string value;
	append_ltx_text(value, V);

	// duplicate & insert
	Item I;
	Sect& data = r_section(sect);
	I.first = line.empty() ? nullptr : line.c_str();
	I.second = value.empty() ? nullptr : value.c_str();

	//#ifdef DEBUG
	// I.comment = (comment?comment:0);
	//#endif
	auto it = std::lower_bound(data.Data.begin(), data.Data.end(), I.first, item_comparator());

	if (it != data.Data.end() && it->first.equal(I.first))
	{
		// Check for "first" matching
		if (0 == xr_strcmp(*it->first, *I.first))
		{
			BOOL b = m_flags.test(eOverrideNames);
			R_ASSERT2(b, make_string("name[%s] already exist in section[%s]", line.c_str(), sect).c_str());
			it->second = I.second;
			it->filename = I.filename;
		}
		else
		{
			data.Data.insert(it, I);
		}
	}
	else
	{
		data.Data.insert(it, I);
	}
	RebuildLineLookup(u32(&data - DATA.data()));
}

void CInifile::w_u8(LPCSTR S, LPCSTR L, u8 V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%d", V);
	w_string(S, L, temp, comment);
}

void CInifile::w_u16(LPCSTR S, LPCSTR L, u16 V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%d", V);
	w_string(S, L, temp, comment);
}

void CInifile::w_u32(LPCSTR S, LPCSTR L, u32 V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%d", V);
	w_string(S, L, temp, comment);
}

void CInifile::w_u64(LPCSTR S, LPCSTR L, u64 V, LPCSTR comment)
{
	string128 temp;
#ifndef _EDITOR
	_ui64toa_s(V, temp, sizeof(temp), 10);
#else
    _ui64toa(V, temp, 10);
#endif
	w_string(S, L, temp, comment);
}

void CInifile::w_s64(LPCSTR S, LPCSTR L, s64 V, LPCSTR comment)
{
	string128 temp;
#ifndef _EDITOR
	_i64toa_s(V, temp, sizeof(temp), 10);
#else
    _i64toa(V, temp, 10);
#endif
	w_string(S, L, temp, comment);
}

void CInifile::w_s8(LPCSTR S, LPCSTR L, s8 V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%d", V);
	w_string(S, L, temp, comment);
}

void CInifile::w_s16(LPCSTR S, LPCSTR L, s16 V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%d", V);
	w_string(S, L, temp, comment);
}

void CInifile::w_s32(LPCSTR S, LPCSTR L, s32 V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%d", V);
	w_string(S, L, temp, comment);
}

void CInifile::w_float(LPCSTR S, LPCSTR L, float V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%f", V);
	w_string(S, L, temp, comment);
}

void CInifile::w_fcolor(LPCSTR S, LPCSTR L, const Fcolor& V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%f,%f,%f,%f", V.r, V.g, V.b, V.a);
	w_string(S, L, temp, comment);
}

void CInifile::w_color(LPCSTR S, LPCSTR L, u32 V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%d,%d,%d,%d", color_get_R(V), color_get_G(V), color_get_B(V), color_get_A(V));
	w_string(S, L, temp, comment);
}

void CInifile::w_ivector2(LPCSTR S, LPCSTR L, const Ivector2& V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%d,%d", V.x, V.y);
	w_string(S, L, temp, comment);
}

void CInifile::w_ivector3(LPCSTR S, LPCSTR L, const Ivector3& V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%d,%d,%d", V.x, V.y, V.z);
	w_string(S, L, temp, comment);
}

void CInifile::w_ivector4(LPCSTR S, LPCSTR L, const Ivector4& V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%d,%d,%d,%d", V.x, V.y, V.z, V.w);
w_string(S, L, temp, comment);
}

void CInifile::w_fvector2(LPCSTR S, LPCSTR L, const Fvector2& V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%f,%f", V.x, V.y);
	w_string(S, L, temp, comment);
}

void CInifile::w_fvector3(LPCSTR S, LPCSTR L, const Fvector3& V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%f,%f,%f", V.x, V.y, V.z);
	w_string(S, L, temp, comment);
}

void CInifile::w_fvector4(LPCSTR S, LPCSTR L, const Fvector4& V, LPCSTR comment)
{
	string128 temp;
	xr_sprintf(temp, sizeof(temp), "%f,%f,%f,%f", V.x, V.y, V.z, V.w);
	w_string(S, L, temp, comment);
}

void CInifile::w_bool(LPCSTR S, LPCSTR L, BOOL V, LPCSTR comment)
{
	w_string(S, L, V ? "on" : "off", comment);
}

void CInifile::remove_line(LPCSTR S, LPCSTR L)
{
	R_ASSERT(!m_flags.test(eReadOnly));

	if (line_exist(S, L))
	{
		Sect& data = r_section(S);
		auto A = std::lower_bound(data.Data.begin(), data.Data.end(), L, item_comparator());
		if (A != data.Data.end() && xr_strcmp(*A->first, L) == 0)
		{
			data.Data.erase(A);
			RebuildLineLookup(u32(&data - DATA.data()));
		}
	}
}
