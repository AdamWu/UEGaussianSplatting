// Copyright Epic Games, Inc. All Rights Reserved.

#include "GaussianGlobalAccumulator.h"
#include "GaussianDataTypes.h"
#include "RHICommandList.h"
#include "RHIResources.h"

void FGaussianGlobalAccumulator::ResizeIfNeeded(FRHICommandListBase& RHICmdList, uint32 NewTotalCount)
{
	// Apply render budget cap: working buffers only need to hold up to MaxRenderBudget splats,
	// not ALL splats. With Nanite LOD compaction, visible count is typically much smaller.
	static IConsoleVariable* CVarBudget = IConsoleManager::Get().FindConsoleVariable(TEXT("gs.MaxRenderBudget"));
	uint32 MaxBudget = (CVarBudget && CVarBudget->GetInt() > 0) ? (uint32)CVarBudget->GetInt() : 0;
	if (MaxBudget > 0 && NewTotalCount > MaxBudget)
	{
		NewTotalCount = MaxBudget;
	}

	if (NewTotalCount <= AllocatedCount)
	{
		return;
	}

	// Add 20% headroom to avoid per-frame reallocation when streaming adds tiles,
	// but never exceed the budget cap.
	uint32 NewAllocatedCount = FMath::Max(NewTotalCount + NewTotalCount / 5, 4096u);
	if (MaxBudget > 0)
	{
		NewAllocatedCount = FMath::Min(NewAllocatedCount, MaxBudget);
	}
	uint32 NewNumTiles = FMath::DivideAndRoundUp(NewAllocatedCount, 1024u);

	UE_LOG(LogTemp, Verbose, TEXT("GaussianGlobalAccumulator: Resizing from %u to %u splats (%u tiles)"),
		AllocatedCount, NewAllocatedCount, NewNumTiles);

	// Release old buffers before reallocation
	Release();

	const uint32 UintStride = sizeof(uint32);
	const uint32 ViewDataStride = sizeof(FGaussianSplatViewData);

	// --- ViewData buffer ---
	{
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalViewDataBuffer"));
		GlobalViewDataBuffer = RHICmdList.CreateStructuredBuffer(
			ViewDataStride,
			NewAllocatedCount * ViewDataStride,
			BUF_UnorderedAccess | BUF_ShaderResource,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalViewDataBufferUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalViewDataBuffer, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(ViewDataStride));
		GlobalViewDataBufferSRV = RHICmdList.CreateShaderResourceView(
			GlobalViewDataBuffer, FRHIViewDesc::CreateBufferSRV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(ViewDataStride));
	}

	// --- Sort distance buffer (primary) ---
	{
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalSortDistanceBuffer"));
		GlobalSortDistanceBuffer = RHICmdList.CreateStructuredBuffer(
			UintStride,
			NewAllocatedCount * UintStride,
			BUF_UnorderedAccess,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalSortDistanceBufferUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalSortDistanceBuffer, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
	}

	// --- Sort distance buffer (alt) ---
	{
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalSortDistanceBufferAlt"));
		GlobalSortDistanceBufferAlt = RHICmdList.CreateStructuredBuffer(
			UintStride,
			NewAllocatedCount * UintStride,
			BUF_UnorderedAccess,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalSortDistanceBufferAltUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalSortDistanceBufferAlt, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
	}

	// --- Sort keys buffer (primary) ---
	{
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalSortKeysBuffer"));
		GlobalSortKeysBuffer = RHICmdList.CreateStructuredBuffer(
			UintStride,
			NewAllocatedCount * UintStride,
			BUF_UnorderedAccess | BUF_ShaderResource,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalSortKeysBufferUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalSortKeysBuffer, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
		GlobalSortKeysBufferSRV = RHICmdList.CreateShaderResourceView(
			GlobalSortKeysBuffer, FRHIViewDesc::CreateBufferSRV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
	}

	// --- Sort keys buffer (alt) ---
	{
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalSortKeysBufferAlt"));
		GlobalSortKeysBufferAlt = RHICmdList.CreateStructuredBuffer(
			UintStride,
			NewAllocatedCount * UintStride,
			BUF_UnorderedAccess,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalSortKeysBufferAltUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalSortKeysBufferAlt, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
	}

	// --- Radix histogram: 256 * NumTiles ---
	{
		uint32 HistogramCount = 256 * NewNumTiles;
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalRadixHistogramBuffer"));
		GlobalRadixHistogramBuffer = RHICmdList.CreateStructuredBuffer(
			UintStride,
			HistogramCount * UintStride,
			BUF_UnorderedAccess,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalRadixHistogramBufferUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalRadixHistogramBuffer, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
	}

	// --- Radix digit offset: 256 entries ---
	{
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalRadixDigitOffsetBuffer"));
		GlobalRadixDigitOffsetBuffer = RHICmdList.CreateStructuredBuffer(
			UintStride,
			256 * UintStride,
			BUF_UnorderedAccess,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalRadixDigitOffsetBufferUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalRadixDigitOffsetBuffer, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
	}

	// --- SortParams: 2 uints — SRV for non-compaction sort, UAV written by PrefixSumCS ---
	{
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalSortParamsBuffer"));
		GlobalSortParamsBuffer = RHICmdList.CreateStructuredBuffer(
			UintStride,
			2 * UintStride,
			BUF_UnorderedAccess | BUF_ShaderResource,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalSortParamsBufferSRV = RHICmdList.CreateShaderResourceView(
			GlobalSortParamsBuffer, FRHIViewDesc::CreateBufferSRV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
		GlobalSortParamsBufferUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalSortParamsBuffer, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
	}

	AllocatedCount = NewAllocatedCount;
	AllocatedNumTiles = NewNumTiles;

	// Invalidate cache since buffers changed
	bHasCachedSortData = false;
}

void FGaussianGlobalAccumulator::EnsureCompactionBuffersAllocated(FRHICommandListBase& RHICmdList)
{
	if (bCompactionBuffersAllocated)
	{
		return;
	}

	UE_LOG(LogTemp, Verbose, TEXT("GaussianGlobalAccumulator: Allocating compaction prefix-sum buffers (MaxProxies=%u)"), MAX_PROXY_COUNT);

	const uint32 UintStride = sizeof(uint32);

	// --- GlobalVisibleCountArray: [MAX_PROXY_COUNT] uints ---
	{
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalVisibleCountArrayBuffer"));
		GlobalVisibleCountArrayBuffer = RHICmdList.CreateStructuredBuffer(
			UintStride,
			MAX_PROXY_COUNT * UintStride,
			BUF_UnorderedAccess | BUF_ShaderResource,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalVisibleCountArrayBufferUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalVisibleCountArrayBuffer, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
		GlobalVisibleCountArrayBufferSRV = RHICmdList.CreateShaderResourceView(
			GlobalVisibleCountArrayBuffer, FRHIViewDesc::CreateBufferSRV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
	}

	// --- GlobalBaseOffsets: [MAX_PROXY_COUNT + 1] uints ---
	{
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalBaseOffsetsBuffer"));
		GlobalBaseOffsetsBuffer = RHICmdList.CreateStructuredBuffer(
			UintStride,
			(MAX_PROXY_COUNT + 1) * UintStride,
			BUF_UnorderedAccess | BUF_ShaderResource,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalBaseOffsetsBufferUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalBaseOffsetsBuffer, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
		GlobalBaseOffsetsBufferSRV = RHICmdList.CreateShaderResourceView(
			GlobalBaseOffsetsBuffer, FRHIViewDesc::CreateBufferSRV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
	}

	// --- GlobalCalcDistIndirectArgs: [3] uints ---
	{
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalCalcDistIndirectArgsBuffer"));
		GlobalCalcDistIndirectArgsBuffer = RHICmdList.CreateStructuredBuffer(
			UintStride,
			3 * UintStride,
			BUF_UnorderedAccess | BUF_DrawIndirect,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalCalcDistIndirectArgsBufferUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalCalcDistIndirectArgsBuffer, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
	}

	// --- GlobalSortIndirectArgsGlobal: [3] uints ---
	{
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalSortIndirectArgsGlobalBuffer"));
		GlobalSortIndirectArgsGlobalBuffer = RHICmdList.CreateStructuredBuffer(
			UintStride,
			3 * UintStride,
			BUF_UnorderedAccess | BUF_DrawIndirect,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalSortIndirectArgsGlobalBufferUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalSortIndirectArgsGlobalBuffer, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
	}

	// --- GlobalDrawIndirectArgs: [5] uints ---
	{
		FRHIResourceCreateInfo CreateInfo(TEXT("GlobalDrawIndirectArgsBuffer"));
		GlobalDrawIndirectArgsBuffer = RHICmdList.CreateStructuredBuffer(
			UintStride,
			5 * UintStride,
			BUF_UnorderedAccess | BUF_DrawIndirect,
			ERHIAccess::UAVCompute,
			CreateInfo
		);
		GlobalDrawIndirectArgsBufferUAV = RHICmdList.CreateUnorderedAccessView(
			GlobalDrawIndirectArgsBuffer, FRHIViewDesc::CreateBufferUAV()
				.SetType(FRHIViewDesc::EBufferType::Structured)
				.SetStride(UintStride));
	}

	bCompactionBuffersAllocated = true;
}

void FGaussianGlobalAccumulator::Release()
{
	GlobalViewDataBuffer.SafeRelease();
	GlobalViewDataBufferUAV.SafeRelease();
	GlobalViewDataBufferSRV.SafeRelease();

	GlobalSortDistanceBuffer.SafeRelease();
	GlobalSortDistanceBufferUAV.SafeRelease();
	GlobalSortDistanceBufferAlt.SafeRelease();
	GlobalSortDistanceBufferAltUAV.SafeRelease();

	GlobalSortKeysBuffer.SafeRelease();
	GlobalSortKeysBufferUAV.SafeRelease();
	GlobalSortKeysBufferSRV.SafeRelease();
	GlobalSortKeysBufferAlt.SafeRelease();
	GlobalSortKeysBufferAltUAV.SafeRelease();

	GlobalRadixHistogramBuffer.SafeRelease();
	GlobalRadixHistogramBufferUAV.SafeRelease();

	GlobalRadixDigitOffsetBuffer.SafeRelease();
	GlobalRadixDigitOffsetBufferUAV.SafeRelease();

	GlobalSortParamsBuffer.SafeRelease();
	GlobalSortParamsBufferSRV.SafeRelease();
	GlobalSortParamsBufferUAV.SafeRelease();

	// Compaction prefix-sum buffers
	GlobalVisibleCountArrayBuffer.SafeRelease();
	GlobalVisibleCountArrayBufferUAV.SafeRelease();
	GlobalVisibleCountArrayBufferSRV.SafeRelease();

	GlobalBaseOffsetsBuffer.SafeRelease();
	GlobalBaseOffsetsBufferUAV.SafeRelease();
	GlobalBaseOffsetsBufferSRV.SafeRelease();

	GlobalCalcDistIndirectArgsBuffer.SafeRelease();
	GlobalCalcDistIndirectArgsBufferUAV.SafeRelease();

	GlobalSortIndirectArgsGlobalBuffer.SafeRelease();
	GlobalSortIndirectArgsGlobalBufferUAV.SafeRelease();

	GlobalDrawIndirectArgsBuffer.SafeRelease();
	GlobalDrawIndirectArgsBufferUAV.SafeRelease();

	AllocatedCount = 0;
	AllocatedNumTiles = 0;
	bHasCachedSortData = false;
	bCompactionBuffersAllocated = false;
}
