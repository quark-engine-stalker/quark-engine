#ifndef r_constantsH
#define r_constantsH
#pragma once

#include "../../xrcore/xr_resource.h"


#include "../xrRenderDX10/dx10ConstantBuffer.h"


class ECORE_API R_constant_setup;

enum
{
	RC_float = 0,
	RC_int = 1,
	RC_bool = 2,
	RC_uint = 3,
	RC_sampler = 99,
	//	DX9 shares index for sampler and texture
	RC_dx10texture = 100,
	//	For DX10 sampler and texture are different resources
	RC_dx11UAV = 101
};

enum
{
	RC_1x1 = 0,
	// vector1, or scalar
	RC_1x4,
	// vector4
	RC_1x3,
	// vector3
	RC_1x2,
	// vector2
	RC_2x4,
	// 4x2 matrix, transpose
	RC_3x4,
	// 4x3 matrix, transpose
	RC_4x4,
	// 4x4 matrix, transpose
	RC_1x4a,
	// array: vector4
	RC_3x4a,
	// array: 4x3 matrix, transpose
	RC_4x4a // array: 4x4 matrix, transpose
};

enum
{
	//	Don't change this since some code relies on magic numbers
	RC_dest_pixel = (1 << 0),
	RC_dest_vertex = (1 << 1),
	RC_dest_sampler = (1 << 2),
	//	For DX10 it's either sampler or texture
	RC_dest_geometry = (1 << 3),
	//	DX10 only
	RC_dest_hull = (1 << 4),
	//	DX11 only
	RC_dest_domain = (1 << 5),
	//	DX11 only
	RC_dest_compute = (1 << 6),
	//	DX11 only
	RC_dest_compute_cb_index_mask = 0xF0000000,
	//	Buffer index == 0..14
	RC_dest_compute_cb_index_shift = 28,
	RC_dest_domain_cb_index_mask = 0x0F000000,
	//	Buffer index == 0..14
	RC_dest_domain_cb_index_shift = 24,
	RC_dest_hull_cb_index_mask = 0x00F00000,
	//	Buffer index == 0..14
	RC_dest_hull_cb_index_shift = 20,
	RC_dest_pixel_cb_index_mask = 0x000F0000,
	//	Buffer index == 0..14
	RC_dest_pixel_cb_index_shift = 16,
	RC_dest_vertex_cb_index_mask = 0x0000F000,
	//	Buffer index == 0..14
	RC_dest_vertex_cb_index_shift = 12,
	RC_dest_geometry_cb_index_mask = 0x00000F00,
	//	Buffer index == 0..14
	RC_dest_geometry_cb_index_shift = 8,
};

enum //	Constant buffer index masks
{
	CB_BufferIndexMask = 0xF,
	//	Buffer index == 0..14

	CB_BufferTypeMask = 0x70,
	CB_BufferPixelShader = 0x10,
	CB_BufferVertexShader = 0x20,
	CB_BufferGeometryShader = 0x30,
	CB_BufferHullShader = 0x40,
	CB_BufferDomainShader = 0x50,
	CB_BufferComputeShader = 0x60,
};

struct ECORE_API R_constant_load
{
	u16 index; // linear index (pixel)
	u16 cls; // element class
	u32 size; // reflected byte size of this variable in the stage

	R_constant_load() : index(u16(-1)), cls(u16(-1)), size(0)
	{
	};

	IC BOOL equal(R_constant_load& C)
	{
		return (index == C.index) && (cls == C.cls) && (size == C.size);
	}
};

struct ECORE_API R_constant : public xr_resource
{
	shared_str name; // HLSL-name
	u16 type; // float=0/integer=1/boolean=2
	u32 destination; // pixel/vertex/(or both)/sampler

	R_constant_load ps;
	R_constant_load vs;
	R_constant_load gs;
	R_constant_load hs;
	R_constant_load ds;
	R_constant_load cs;
	R_constant_load samp;
	R_constant_setup* handler;

	R_constant() : type(u16(-1)), destination(0), handler(NULL)
	{
	};

	IC R_constant_load& get_load(u32 destination)
	{
		static R_constant_load fake;
		switch (destination & 0xFF)
		{
		case RC_dest_vertex:
			return vs;
		case RC_dest_pixel:
			return ps;
		case RC_dest_geometry:
			return gs;
		case RC_dest_hull:
			return hs;
		case RC_dest_domain:
			return ds;
		case RC_dest_compute:
			return cs;
		default:
			FATAL("invalid enumeration for shader");
		}
		return fake;
	}

	IC BOOL equal(R_constant& C)
	{
		return (0 == xr_strcmp(name, C.name)) && (type == C.type) && (destination == C.destination) && ps.equal(C.ps) &&
			vs.equal(C.vs) && gs.equal(C.gs) && hs.equal(C.hs) && ds.equal(C.ds) && cs.equal(C.cs) &&
			samp.equal(C.samp) && handler == C.handler;
	}

	IC BOOL equal(R_constant* C)
	{
		return equal(*C);
	}
};

typedef resptr_core<R_constant, resptr_base<R_constant>> ref_constant;

// Automatic constant setup
class ECORE_API R_constant_setup
{
public:
	virtual void setup(R_constant* C) = 0;

	virtual ~R_constant_setup()
	{
	}
};

class ECORE_API R_constant_table : public xr_resource_flagged
{
public:
	enum { MaxCBuffers = 14 };

	typedef xr_vector<ref_constant> c_table;
	c_table table;

	struct cb_table_record
	{
		u32 first; // buffer type | slot
		ref_cbuffer second;
		u32 used_size; // the shader reads only bytes [0, used_size) of the buffer
	};
	typedef xr_vector<cb_table_record> cb_table;
	cb_table m_CBTable;

	struct cb_binding_table
	{
		dx10ConstantBuffer* pixel[MaxCBuffers];
		dx10ConstantBuffer* vertex[MaxCBuffers];
		dx10ConstantBuffer* geometry[MaxCBuffers];
		dx10ConstantBuffer* hull[MaxCBuffers];
		dx10ConstantBuffer* domain[MaxCBuffers];
		dx10ConstantBuffer* compute[MaxCBuffers];
		u32 pixel_count;
		u32 vertex_count;
		u32 geometry_count;
		u32 hull_count;
		u32 domain_count;
		u32 compute_count;

		cb_binding_table()
			: pixel_count(0), vertex_count(0), geometry_count(0), hull_count(0),
			  domain_count(0), compute_count(0)
		{
			for (u32 i = 0; i < MaxCBuffers; ++i)
			{
				pixel[i] = 0;
				vertex[i] = 0;
				geometry[i] = 0;
				hull[i] = 0;
				domain[i] = 0;
				compute[i] = 0;
			}
		}
	};

	cb_binding_table m_CBBindings;
private:
	xr_unordered_flat_map<shared_str, R_constant*> m_NameLookup;
	void fatal(LPCSTR s);
	void rebuild_cb_bindings();
	void rebuild_name_lookup();

	BOOL parseConstants(ID3DShaderReflectionConstantBuffer* pTable, u32 destination, u32& used_size);
	BOOL parseResources(ID3DShaderReflection* pReflection, int ResNum, u32 destination);

public:
	~R_constant_table();

	void clear();
	BOOL parse(void* desc, u32 destination);
	void merge(R_constant_table* C);
	R_constant* get(LPCSTR name); // slow search
	R_constant* get(shared_str& name); // fast search

	BOOL equal(R_constant_table& C);
	BOOL equal(R_constant_table* C) { return equal(*C); }
	BOOL empty() { return 0 == table.size(); }
private:
};

typedef resptr_core<R_constant_table, resptr_base<R_constant_table>> ref_ctable;

#include "../xrRenderDX10/dx10ConstantBuffer_impl.h"

#endif
