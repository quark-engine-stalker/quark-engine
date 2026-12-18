#ifndef	dx10ConstantBuffer_impl_included
#define	dx10ConstantBuffer_impl_included
#pragma once

#include <immintrin.h>

namespace dx10_constant_buffer_detail
{
ICF bool equal_16_bytes(const BYTE* left, const BYTE* right)
{
	const __m128i difference = _mm_xor_si128(
		_mm_loadu_si128(reinterpret_cast<const __m128i*>(left)),
		_mm_loadu_si128(reinterpret_cast<const __m128i*>(right)));
	return _mm_testz_si128(difference, difference) != 0;
}

#if defined(__AVX__)
ICF bool equal_32_bytes(const BYTE* left, const BYTE* right)
{
	const __m256i difference = _mm256_castps_si256(_mm256_xor_ps(
		_mm256_loadu_ps(reinterpret_cast<const float*>(left)),
		_mm256_loadu_ps(reinterpret_cast<const float*>(right))));
	return _mm256_testz_si256(difference, difference) != 0;
}
#else
ICF bool equal_32_bytes(const BYTE* left, const BYTE* right)
{
	return equal_16_bytes(left, right) && equal_16_bytes(left + 16, right + 16);
}
#endif

template <typename T>
ICF T load_unaligned(const BYTE* source)
{
	T value;
	CopyMemory(&value, source, sizeof(value));
	return value;
}

ICF bool equal_data(const BYTE* left, const BYTE* right, u32 size)
{
	if (left == right)
		return true;

	// Shader constants overwhelmingly use these fixed widths. Keeping them
	// inline avoids a CRT memcmp call for every scalar, vector and matrix set.
	switch (size)
	{
	case 4:
		return load_unaligned<u32>(left) == load_unaligned<u32>(right);
	case 8:
		return load_unaligned<u64>(left) == load_unaligned<u64>(right);
	case 12:
		return load_unaligned<u64>(left) == load_unaligned<u64>(right) &&
			load_unaligned<u32>(left + 8) == load_unaligned<u32>(right + 8);
	case 16:
		return equal_16_bytes(left, right);
	case 32:
		return equal_32_bytes(left, right);
	case 48:
		return equal_32_bytes(left, right) && equal_16_bytes(left + 32, right + 32);
	case 64:
		return equal_32_bytes(left, right) && equal_32_bytes(left + 32, right + 32);
	default:
		return memcmp(left, right, size) == 0;
	}
}
} // namespace dx10_constant_buffer_detail

IC Fvector4* dx10ConstantBuffer::Access(u16 offset)
{
	//	Check buffer size in client code: don't know if actual data will cross
	//	buffer boundaries.
	VERIFY(offset<(int)m_uiBufferSize);
	BYTE* res = ((BYTE*)m_pBufferData) + offset;
	return (Fvector4*)res;
}

ICF bool dx10ConstantBuffer::UpdateData(u16 offset, const void* data, u32 dataSize)
{
	VERIFY(static_cast<u32>(offset) + dataSize <= m_uiBufferSize);
	BYTE* const destination = static_cast<BYTE*>(m_pBufferData) + offset;
	if (dx10_constant_buffer_detail::equal_data(
		destination, static_cast<const BYTE*>(data), dataSize))
		return false;

	CopyMemory(destination, data, dataSize);
	m_bChanged = true;
	return true;
}

IC bool dx10ConstantBuffer::SetData(R_constant_load& L, u32 relativeOffset, const void* data, u32 dataSize)
{
	const u64 offset = static_cast<u64>(L.index) + relativeOffset;
	if (!data || !dataSize || offset > u16(-1) || offset > m_uiBufferSize || dataSize > m_uiBufferSize - offset)
		return false;

	return UpdateData(static_cast<u16>(offset), data, dataSize);
}

// Writes only this variable's reflected range, zeroing unwritten rows.
IC bool dx10ConstantBuffer::SetBytes(R_constant_load& L, const void* data, u32 dataSize)
{
	if (!data || L.index > m_uiBufferSize || L.size > m_uiBufferSize - L.index)
		return false;
	const u32 copied = _min(dataSize, L.size);
	bool changed = copied && UpdateData(L.index, data, copied);
	BYTE* tail = static_cast<BYTE*>(m_pBufferData) + L.index + copied;
	const u32 rest = L.size - copied;
	for (u32 i = 0; i < rest; ++i)
		if (tail[i])
		{
			ZeroMemory(tail, rest);
			m_bChanged = true;
			return true;
		}
	return changed;
}

// Typed setters already know the shader register width. Keeping it constant
// avoids classifying the byte count again and calling a variable-size memcpy.
template <u32 Size>
ICF bool dx10ConstantBuffer::UpdateDataFixed(u64 offset, const void* data)
{
	// Array indices come from the mesh or effect, independent of the loaded
	// shader layout. Validate the full byte range before the SIMD comparison.
	if (offset + Size > m_uiBufferSize)
		return false;
	BYTE* const destination = static_cast<BYTE*>(m_pBufferData) + offset;
	if (dx10_constant_buffer_detail::equal_data(
		destination, static_cast<const BYTE*>(data), Size))
		return false;
	CopyMemory(destination, data, Size);
	m_bChanged = true;
	return true;
}

IC bool dx10ConstantBuffer::set(R_constant* C, R_constant_load& L, const Fmatrix& A)
{
	VERIFY(RC_float == C->type);
	Fvector4 data[4];
	switch (L.cls)
	{
	case RC_2x4:
		data[0].set(A._11, A._21, A._31, A._41);
		data[1].set(A._12, A._22, A._32, A._42);
		return UpdateDataFixed<2 * lineSize>(L.index, data);
	case RC_3x4:
		data[0].set(A._11, A._21, A._31, A._41);
		data[1].set(A._12, A._22, A._32, A._42);
		data[2].set(A._13, A._23, A._33, A._43);
		return UpdateDataFixed<3 * lineSize>(L.index, data);
	case RC_4x4:
		data[0].set(A._11, A._21, A._31, A._41);
		data[1].set(A._12, A._22, A._32, A._42);
		data[2].set(A._13, A._23, A._33, A._43);
		data[3].set(A._14, A._24, A._34, A._44);
		return UpdateDataFixed<4 * lineSize>(L.index, data);
	default:
#ifdef DEBUG
		Debug.fatal		(DEBUG_INFO,"Invalid constant run-time-type for '%s'",*C->name);
#else
		NODEFAULT;
#endif
	}
	return false;
}

IC bool dx10ConstantBuffer::set(R_constant* C, R_constant_load& L, const Fvector4& A)
{
	VERIFY(RC_float == C->type);
	VERIFY(RC_1x4 == L.cls || RC_1x3 == L.cls || RC_1x2 == L.cls || RC_1x1 == L.cls);
	switch (L.cls)
	{
	// a shader may declare a float4 engine constant as a scalar (SSS ssfx_wpn_dof_2): write only that float
	case RC_1x1:
		return UpdateDataFixed<sizeof(float)>(L.index, &A.x);
	case RC_1x2:
		return UpdateDataFixed<2 * sizeof(float)>(L.index, &A.x);
	case RC_1x3:
		return UpdateDataFixed<3 * sizeof(float)>(L.index, &A.x);
	case RC_1x4:
		return UpdateDataFixed<4 * sizeof(float)>(L.index, &A.x);
	default:
		NODEFAULT;
	}
	return false;
}

IC bool dx10ConstantBuffer::set(R_constant* C, R_constant_load& L, float A)
{
	VERIFY(RC_float == C->type);
	VERIFY(RC_1x1 == L.cls);
	return UpdateDataFixed<sizeof(A)>(L.index, &A);
}

IC bool dx10ConstantBuffer::set(R_constant* C, R_constant_load& L, int A)
{
	VERIFY(RC_int == C->type);
	VERIFY(RC_1x1 == L.cls);
	return UpdateDataFixed<sizeof(A)>(L.index, &A);
}

IC bool dx10ConstantBuffer::seta(R_constant* C, R_constant_load& L, u32 e, const Fmatrix& A)
{
	VERIFY(RC_float == C->type);
	u64 base;
	Fvector4 data[4];
	switch (L.cls)
	{
	case RC_2x4:
		base = L.index + 2 * lineSize * static_cast<u64>(e);
		data[0].set(A._11, A._21, A._31, A._41);
		data[1].set(A._12, A._22, A._32, A._42);
		return UpdateDataFixed<2 * lineSize>(base, data);
	case RC_3x4:
		base = L.index + 3 * lineSize * static_cast<u64>(e);
		data[0].set(A._11, A._21, A._31, A._41);
		data[1].set(A._12, A._22, A._32, A._42);
		data[2].set(A._13, A._23, A._33, A._43);
		return UpdateDataFixed<3 * lineSize>(base, data);
	case RC_4x4:
		base = L.index + 4 * lineSize * static_cast<u64>(e);
		data[0].set(A._11, A._21, A._31, A._41);
		data[1].set(A._12, A._22, A._32, A._42);
		data[2].set(A._13, A._23, A._33, A._43);
		data[3].set(A._14, A._24, A._34, A._44);
		return UpdateDataFixed<4 * lineSize>(base, data);
	default:
#ifdef DEBUG
		Debug.fatal		(DEBUG_INFO,"Invalid constant run-time-type for '%s'",*C->name);
#else
		NODEFAULT;
#endif
	}
	return false;
}

IC bool dx10ConstantBuffer::seta(R_constant* C, R_constant_load& L, u32 e, const Fvector4& A)
{
	VERIFY(RC_float == C->type);
	VERIFY(RC_1x4 == L.cls || RC_1x3 == L.cls || RC_1x2 == L.cls);

	const u64 base = L.index + lineSize * static_cast<u64>(e);
	return UpdateDataFixed<lineSize>(base, &A);
}

IC void* dx10ConstantBuffer::AccessDirect(R_constant_load& L, u32 DataSize)
{
	if (L.index >= m_uiBufferSize || DataSize > m_uiBufferSize - L.index)
		return nullptr;

	m_bChanged = true;
	return static_cast<BYTE*>(m_pBufferData) + L.index;
}

#endif	//	dx10ConstantBuffer_impl_included
