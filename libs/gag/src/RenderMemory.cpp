// SPDX-License-Identifier: GPL-3.0-or-later
#include "GraphicContextPrivate.h"
#include <RenderMemory.h>
#include <PerformanceTelemetry.h>
#include <AssetLoader.h>
#include <RenderBatch.h>
#include <RenderDevice.h>
#include <RenderResources.h>
#include <SDLGraphicContext.h>
#include <algorithm>
#include <tuple>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <sys/resource.h>
#endif
#ifdef __APPLE__
#include <mach/mach.h>
#endif

namespace GAGCore::RenderMemory
{
namespace
{
std::array<std::size_t, unsigned(Auxiliary::Count)> auxiliaryBytes{};
constexpr const char *auxiliaryNames[unsigned(Auxiliary::Count)]{
	"gpu_frame_cache_bytes", "gpu_skin_atlas_bytes", "gpu_view_tile_bytes"};

std::size_t peakResident()
{
#if defined(_WIN32) || defined(__EMSCRIPTEN__)
	return 0; // Not measured here; use the platform's own tools.
#else
	rusage usage{};
	if (getrusage(RUSAGE_SELF, &usage)) return 0;
#ifdef __APPLE__
	return std::size_t(usage.ru_maxrss);
#else
	return std::size_t(usage.ru_maxrss) * 1024;
#endif
#endif
}
//! Current and peak physical footprint; zeros where the platform has no such ledger.
std::pair<std::size_t, std::size_t> footprint()
{
#ifdef __APPLE__
	task_vm_info_data_t info{};
	mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
	if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS)
		return {};
	// The peak ledger arrived with revision 2 of the structure.
	const std::size_t peak = count >= TASK_VM_INFO_REV2_COUNT ? std::size_t(info.ledger_phys_footprint_peak) : 0;
	return {std::size_t(info.phys_footprint), peak};
#else
	return {};
#endif
}
} // namespace

void setAuxiliary(Auxiliary kind, std::size_t bytes) { auxiliaryBytes[unsigned(kind)] = bytes; }

std::size_t trackedGpuBytes()
{
	auto bytes = DrawableSurface::allocatedTextureBytes();
	for (const auto auxiliary : auxiliaryBytes) bytes += auxiliary;
	return bytes;
}

Report report()
{
	Report result;
	const auto pixels = DrawableSurface::residentPixels();
	result.cpuSurfaces = pixels.surfaces;
	result.cpuSurfaceBytes = pixels.surfaceBytes;
	result.cpuPreparedBytes = pixels.preparedBytes;
#ifdef HAVE_OPENGL
	if (_gc)
		if (const auto *batch = _gc->getRenderBatch())
			result.gpuArrayBytes = batch->textureBytes();
#endif
	const auto textures = DrawableSurface::allocatedTextureBytes();
	result.gpuSurfaceBytes = textures - std::min(textures, result.gpuArrayBytes);
	result.gpuAuxiliaryBytes = auxiliaryBytes;
	if (_gc)
	{
		if (auto *device = _gc->renderDevice()) result.deviceResourceBytes = device->telemetry().resourceBytes;
		if (auto *resources = _gc->renderResources())
		{
			result.deviceSnapshotBytes = resources->retainedBytes();
			result.deviceSharedBytes = resources->sharedBytes();
		}
		result.frozenPixelWrites = DrawableSurface::frozenPixelWrites();
		result.deviceRetainedBytes = _gc->retainedDeviceSnapshotBytes();
	}
	const auto decodes = AssetLoader::decodeTotals();
	result.imageDecodes = decodes.images;
	result.imageDecodedBytes = decodes.bytes;
	result.peakResidentBytes = peakResident();
	std::tie(result.footprintBytes, result.peakFootprintBytes) = footprint();
	return result;
}

std::string fields(const Report &report)
{
	std::string text = "cpu_surfaces=" + std::to_string(report.cpuSurfaces) +
		" cpu_surface_bytes=" + std::to_string(report.cpuSurfaceBytes) +
		" cpu_prepared_bytes=" + std::to_string(report.cpuPreparedBytes) +
		" gpu_surface_bytes=" + std::to_string(report.gpuSurfaceBytes) +
		" gpu_array_bytes=" + std::to_string(report.gpuArrayBytes) +
		" device_snapshot_bytes=" + std::to_string(report.deviceSnapshotBytes) +
		" device_retained_bytes=" + std::to_string(report.deviceRetainedBytes) +
		" device_shared_bytes=" + std::to_string(report.deviceSharedBytes) +
		" frozen_pixel_writes=" + std::to_string(report.frozenPixelWrites);
	for (unsigned i = 0; i < unsigned(Auxiliary::Count); ++i)
		text += std::string(" ") + auxiliaryNames[i] + "=" + std::to_string(report.gpuAuxiliaryBytes[i]);
	text += " device_resource_bytes=" + std::to_string(report.deviceResourceBytes);
	text += " image_decodes=" + std::to_string(report.imageDecodes) +
		" image_decoded_bytes=" + std::to_string(report.imageDecodedBytes) +
		" peak_rss_bytes=" + std::to_string(report.peakResidentBytes) +
		" footprint_bytes=" + std::to_string(report.footprintBytes) +
		" peak_footprint_bytes=" + std::to_string(report.peakFootprintBytes);
	return text;
}

SpriteCpuBytes spriteCpuBytes()
{
	SpriteCpuBytes bytes;
	Sprite::cpuMemory(bytes);
	return bytes;
}

void memorySource(void *graphicContext, PerformanceTelemetry::MemoryTally &tally)
{
	using PerformanceTelemetry::Id;
	auto *gc = static_cast<GraphicContext *>(graphicContext);
	if (!gc || gc != _gc)
		return;
	// Both walks visit each live surface or sprite frame once: a few thousand on a
	// loaded map, well under a millisecond once a second.
	const auto pixels = DrawableSurface::residentPixels();
	const auto sprites = spriteCpuBytes();
	const std::uint64_t spriteBytes = sprites.native + sprites.highResolution + sprites.teamColour;
	tally.set(Id::MemorySpritesNative, sprites.native);
	tally.set(Id::MemorySpritesHD, sprites.highResolution);
	tally.set(Id::MemoryTeamColour, sprites.teamColour);
	// Every other drawable's pixels: menus, text, overview and terrain pages until a
	// terrain source claims its own.
	tally.set(Id::MemorySurfacesOther,
			  pixels.surfaceBytes > spriteBytes ? pixels.surfaceBytes - spriteBytes : 0);
	tally.set(Id::MemoryUploadStaging, pixels.preparedBytes);
	// Snapshots sharing a frozen surface's pixels (sharedBytes) cost nothing more:
	// those pixels are already counted with their surface above.
	std::uint64_t snapshots = 0;
	if (auto *resources = gc->renderResources())
	{
		const std::size_t retained = resources->retainedBytes(), shared = resources->sharedBytes();
		snapshots = retained > shared ? retained - shared : 0;
	}
	tally.set(Id::MemoryDeviceSnapshots, snapshots);
	// The same figure render.resource_bytes records each frame, read again here.
	if (auto *device = gc->renderDevice())
		tally.set(Id::MemoryRenderGPU, device->telemetry().resourceBytes);
	else
		tally.set(Id::MemoryRenderGPU, trackedGpuBytes());
}

std::vector<SpriteUsage> sprites()
{
	std::vector<SpriteUsage> usage;
	Sprite::memoryUsage(usage);
	std::sort(usage.begin(), usage.end(), [](const SpriteUsage &a, const SpriteUsage &b)
	{
		const auto total = [](const SpriteUsage &u) { return u.nativeCpuBytes + u.highResolutionCpuBytes + u.gpuBytes; };
		return total(a) != total(b) ? total(a) > total(b) : a.name < b.name;
	});
	return usage;
}
} // namespace GAGCore::RenderMemory
